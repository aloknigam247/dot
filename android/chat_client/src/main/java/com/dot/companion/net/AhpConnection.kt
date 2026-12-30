package com.dot.companion.net

import com.dot.companion.AhpTranscript
import com.dot.companion.model.SessionInfo
import com.dot.companion.model.UiMessage
import com.microsoft.agenthostprotocol.Ahp
import com.microsoft.agenthostprotocol.chatReducer
import com.microsoft.agenthostprotocol.generated.ActionEnvelope
import com.microsoft.agenthostprotocol.generated.ActionType
import com.microsoft.agenthostprotocol.generated.AhpClientNotifications
import com.microsoft.agenthostprotocol.generated.AhpCommands
import com.microsoft.agenthostprotocol.generated.ChatDeltaAction
import com.microsoft.agenthostprotocol.generated.ChatState
import com.microsoft.agenthostprotocol.generated.ChatTurnStartedAction
import com.microsoft.agenthostprotocol.generated.DispatchActionParams
import com.microsoft.agenthostprotocol.generated.InitializeParams
import com.microsoft.agenthostprotocol.generated.InitializeResult
import com.microsoft.agenthostprotocol.generated.JsonRpcNotification
import com.microsoft.agenthostprotocol.generated.JsonRpcRequest
import com.microsoft.agenthostprotocol.generated.ListSessionsParams
import com.microsoft.agenthostprotocol.generated.ListSessionsResult
import com.microsoft.agenthostprotocol.generated.MarkdownResponsePart
import com.microsoft.agenthostprotocol.generated.Message
import com.microsoft.agenthostprotocol.generated.MessageKind
import com.microsoft.agenthostprotocol.generated.MessageOrigin
import com.microsoft.agenthostprotocol.generated.ResponsePartKind
import com.microsoft.agenthostprotocol.generated.ResponsePartMarkdown
import com.microsoft.agenthostprotocol.generated.SUPPORTED_PROTOCOL_VERSIONS
import com.microsoft.agenthostprotocol.generated.SessionState
import com.microsoft.agenthostprotocol.generated.Snapshot
import com.microsoft.agenthostprotocol.generated.SnapshotState
import com.microsoft.agenthostprotocol.generated.StateActionChatDelta
import com.microsoft.agenthostprotocol.generated.StateActionChatTurnStarted
import com.microsoft.agenthostprotocol.generated.SubscribeParams
import com.microsoft.agenthostprotocol.generated.SubscribeResult
import com.microsoft.agenthostprotocol.sessionReducer
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.serialization.KSerializer
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import java.time.Instant
import java.util.UUID
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicLong

/**
 * A single live connection to an Agent Host Protocol (AHP) server over a WebSocket.
 *
 * The socket is the source of truth: on open the client runs the JSON-RPC handshake
 * (`initialize` → `listSessions` → `subscribe` to every session, then to every chat
 * of each session) and folds the resulting `chat/` action stream through the
 * canonical AHP reducers ([chatReducer] / [sessionReducer]). The folded [ChatState]s
 * are projected to a flat [UiMessage] transcript via [AhpTranscript].
 *
 * All inbound frame handling runs on OkHttp's single reader thread, which delivers
 * listener callbacks serially. Session selection ([selectSession]) can arrive on
 * another thread, so the RPC bookkeeping shared with it ([pending] /
 * [subscribedChannels] / [nextId]) is guarded by [ioLock]; the folded state maps
 * ([chats] / [sessions]) are touched only on the reader thread. [outboundChatUri]
 * and the [StateFlow]s are read off-thread; those are `@Volatile` / thread-safe.
 * There is deliberately no automatic reconnect — the owner reconnects by discarding
 * this instance and creating a new one.
 *
 * [progress] reports diagnostic stages without changing [state]'s socket-level meaning.
 * A connection created without a [client] owns its default client and releases it on [close].
 */
class AhpConnection(private val endpoint: String, private val logger: ChatLogger, client: OkHttpClient? = null) :
    HostConnection {
    private val httpClient = client ?: defaultClient()
    private val ownsClient = client == null

    private val _state = MutableStateFlow(ConnectionState.Disconnected)
    override val state: StateFlow<ConnectionState> = _state.asStateFlow()

    private val _progress = MutableStateFlow(HostProgress())
    override val progress: StateFlow<HostProgress> = _progress.asStateFlow()

    private val _transcript = MutableStateFlow<List<UiMessage>>(emptyList())
    override val transcript: StateFlow<List<UiMessage>> = _transcript.asStateFlow()

    private val _availableSessions = MutableStateFlow<List<SessionInfo>>(emptyList())
    override val availableSessions: StateFlow<List<SessionInfo>> = _availableSessions.asStateFlow()

    private val _selectedSession = MutableStateFlow<String?>(null)
    val selectedSession: StateFlow<String?> = _selectedSession.asStateFlow()

    private val chats = LinkedHashMap<String, ChatState>()
    private val sessions = LinkedHashMap<String, SessionState>()
    private val subscribedChannels = HashSet<String>()
    private val pending = HashMap<Long, Pending>()
    private val ioLock = Any()

    // Subscriptions issued since selection that must answer before the chat is ready; guarded by ioLock.
    private val awaitingReady = HashSet<String>()
    private var readyTracking = false

    @Volatile
    private var closed = false

    private val nextId = AtomicLong(1)
    private val clientSeq = AtomicLong(1)
    private val clientId = UUID.randomUUID().toString()

    @Volatile
    private var outboundChatUri: String? = null

    @Volatile
    private var webSocket: WebSocket? = null

    private enum class PendingKind(val operation: String) {
        Initialize("initialize"),
        ListSessions("listSessions"),
        Subscribe("subscribe"),
    }

    private data class Pending(val kind: PendingKind, val channel: String? = null)

    /** Opens the socket. Callbacks drive the rest of the lifecycle. */
    override fun start() {
        _state.value = ConnectionState.Connecting
        _progress.value = HostProgress(ProgressStage.Connecting)
        webSocket = httpClient.newWebSocket(requestFor(endpoint), Listener())
    }

    /** Releases the socket and any owned client; the mirror is discarded with this instance. */
    override fun close() {
        closed = true
        webSocket?.cancel()
        webSocket = null

        _state.value = ConnectionState.Disconnected
        _progress.update { if (it.stage == ProgressStage.Failed) it else it.copy(stage = ProgressStage.Closed) }

        if (ownsClient) {
            httpClient.dispatcher.executorService.shutdown()
            httpClient.connectionPool.evictAll()
        }
    }

    /**
     * Starts a new turn on the default chat by dispatching a `chat/turnStarted`
     * action. Returns false when not connected or no chat is available yet.
     */
    override fun send(text: String): Boolean {
        val socket = webSocket ?: return false
        val chatUri = outboundChatUri ?: return false

        val action =
            ChatTurnStartedAction(
                type = ActionType.CHAT_TURN_STARTED,
                turnId = UUID.randomUUID().toString(),
                startedAt = Instant.now().toString(),
                message = Message(text = text, origin = MessageOrigin(kind = MessageKind.USER)),
            )
        val params =
            DispatchActionParams(
                channel = chatUri,
                clientSeq = clientSeq.getAndIncrement(),
                action = StateActionChatTurnStarted(action),
            )
        val notification = AhpClientNotifications.dispatchAction(params)

        return socket.send(
            Ahp.json.encodeToString(JsonRpcNotification.serializer(DispatchActionParams.serializer()), notification),
        )
    }

    /**
     * Chooses which host session to observe and send to. Subscribes to that session
     * (and, transitively, its chats); the transcript is then scoped to it because no
     * other session is subscribed. Called at most once per connection — the picker is
     * shown only while no session is selected. A no-op if already selected.
     */
    override fun selectSession(resource: String) {
        if (_selectedSession.value == resource) return
        _selectedSession.value = resource

        synchronized(ioLock) {
            readyTracking = true
            pending.values.filter { it.kind == PendingKind.Subscribe }.mapNotNullTo(awaitingReady) { it.channel }
            _progress.update { if (it.stage in SELECTABLE) it.copy(stage = ProgressStage.Subscribing) else it }
            subscribeChannel(resource)
        }
    }

    private inner class Listener : WebSocketListener() {
        override fun onOpen(webSocket: WebSocket, response: Response) {
            if (closed) {
                webSocket.cancel()
                return
            }

            _state.value = ConnectionState.Connected
            advance(ProgressStage.Initializing, ProgressStage.Connecting)
            sendInitialize()
        }

        override fun onMessage(webSocket: WebSocket, text: String) {
            if (!closed) handleFrame(text)
        }

        override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
            webSocket.close(NORMAL_CLOSURE, null)
            _state.value = ConnectionState.Disconnected
            if (!closed) fail("websocket", "closed by peer (code $code)")
        }

        override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
            _state.value = ConnectionState.Disconnected
            if (!closed) fail("websocket", Redaction.failure(t) + (response?.let { " (HTTP ${it.code})" } ?: ""))
        }
    }

    private fun advance(to: ProgressStage, from: ProgressStage) {
        _progress.update { if (it.stage == from) it.copy(stage = to) else it }
    }

    /** Records a terminal failure; the first failure wins and a closed connection stays closed. */
    private fun fail(operation: String, summary: String) {
        _progress.update {
            if (it.stage == ProgressStage.Failed || it.stage == ProgressStage.Closed) {
                it
            } else {
                HostProgress(ProgressStage.Failed, it.stage, Diagnostic(operation, summary))
            }
        }
    }

    /** Attaches a non-fatal diagnostic without changing the stage. */
    private fun note(operation: String, summary: String) {
        _progress.update {
            if (it.stage == ProgressStage.Failed || it.stage == ProgressStage.Closed) {
                it
            } else {
                it.copy(diagnostic = Diagnostic(operation, summary))
            }
        }
    }

    private fun handleFrame(text: String) {
        try {
            dispatchFrame(text)
        } catch (e: Exception) {
            logger.error("dropped malformed frame: ${e.message}", e)
            note("frame", "dropped malformed frame (${Redaction.failure(e)})")
        }
    }

    /** Fails initialize/listSessions permanently; frees a subscribe channel so it can be retried. */
    private fun onRpcError(pending: Pending, code: Long?) {
        val summary = "rpc error ${code ?: "without code"}"
        when (pending.kind) {
            PendingKind.Initialize, PendingKind.ListSessions -> {
                fail(pending.kind.operation, summary)
                close()
            }
            PendingKind.Subscribe ->
                pending.channel?.let { channel ->
                    val required =
                        synchronized(ioLock) {
                            subscribedChannels.remove(channel)
                            awaitingReady.remove(channel)
                        }
                    if (required) fail(pending.kind.operation, summary)
                }
        }
    }

    /** Marks the chat ready once every subscription required by the selection answered with a target chat. */
    private fun subscriptionSettled(channel: String?) {
        val hasTarget = outboundChatUri != null
        synchronized(ioLock) {
            if (channel == null || !awaitingReady.remove(channel) || awaitingReady.isNotEmpty()) return
            if (hasTarget) readyTracking = false
        }

        if (hasTarget) {
            advance(ProgressStage.ChatReady, ProgressStage.Subscribing)
        } else {
            note("subscribe", "selected session has no chat")
        }
    }

    private fun dispatchFrame(text: String) {
        val frame = Ahp.json.parseToJsonElement(text).jsonObject
        val id = frame["id"]?.jsonPrimitive?.longOrNull

        if (id != null && (frame.containsKey("result") || frame.containsKey("error"))) {
            handleRpcResponse(id, frame)
            return
        }

        when (frame["method"]?.jsonPrimitive?.contentOrNull) {
            "action" ->
                frame["params"]?.let { params ->
                    try {
                        applyAction(Ahp.json.decodeFromJsonElement(ActionEnvelope.serializer(), params))
                    } catch (e: Exception) {
                        logger.error("dropped malformed action: ${e.message}", e)
                        note("action", "dropped malformed action (${Redaction.failure(e)})")
                    }
                }
            "root/sessionAdded" -> {
                val summary = frame["params"]?.jsonObject?.get("summary")?.jsonObject
                val resource = summary?.get("resource")?.jsonPrimitive?.contentOrNull
                if (resource != null) {
                    val title = summary["title"]?.jsonPrimitive?.contentOrNull ?: resource
                    addSession(SessionInfo(resource, title))
                }
            }
        }
    }

    private fun handleRpcResponse(id: Long, frame: JsonObject) {
        val request = synchronized(ioLock) { pending.remove(id) } ?: return

        if (frame.containsKey("error")) {
            logger.error("rpc error id=$id kind=${request.kind} err=${frame["error"]}", null)
            val code = ((frame["error"] as? JsonObject)?.get("code") as? JsonPrimitive)?.longOrNull
            onRpcError(request, code)
            return
        }

        val result = frame["result"] ?: return
        when (request.kind) {
            PendingKind.Initialize -> {
                val initialization = Ahp.json.decodeFromJsonElement(InitializeResult.serializer(), result)
                initialization.snapshots.forEach(::applySnapshot)
                advance(ProgressStage.Listing, ProgressStage.Initializing)
                sendListSessions()
            }
            PendingKind.ListSessions -> {
                val catalog = Ahp.json.decodeFromJsonElement(ListSessionsResult.serializer(), result)
                publishSessions(catalog.items.map { SessionInfo(it.resource, it.title) })
                advance(ProgressStage.CatalogReady, ProgressStage.Listing)
            }
            PendingKind.Subscribe -> {
                val subscription = Ahp.json.decodeFromJsonElement(SubscribeResult.serializer(), result)
                subscription.snapshot?.let(::applySnapshot)
                subscriptionSettled(request.channel)
            }
        }
    }

    /** Publishes the discovered session list. Selection is always an explicit user choice. */
    private fun publishSessions(discovered: List<SessionInfo>) {
        _availableSessions.value = discovered
    }

    /** Appends a dynamically announced session, de-duplicated by resource. */
    private fun addSession(info: SessionInfo) {
        val current = _availableSessions.value
        if (current.any { it.resource == info.resource }) return
        publishSessions(current + info)
    }

    private fun applyAction(envelope: ActionEnvelope) {
        val channel = envelope.channel
        val chat = chats[channel]
        if (chat != null) {
            val action = envelope.action
            chats[channel] =
                if (action is StateActionChatDelta) foldChatDelta(chat, action.value) else chatReducer(chat, action)
            publishTranscript()
            return
        }

        val session = sessions[channel]
        if (session != null) {
            val updatedSession = sessionReducer(session, envelope.action)
            sessions[channel] = updatedSession
            subscribeChatsOf(updatedSession)
        }
    }

    /**
     * Folds a `chat/delta` chunk into the active turn. The host streams markdown as a
     * sequence of deltas keyed by [ChatDeltaAction.partId] without a preceding
     * `chat/responsePart`, so the canonical reducer never materialises the part; we
     * append the chunk to the matching markdown part here (creating it on first sight)
     * so streaming text renders live instead of only after a resubscribe snapshot.
     */
    private fun foldChatDelta(chat: ChatState, delta: ChatDeltaAction): ChatState {
        val active = chat.activeTurn ?: return chat
        val parts = active.responseParts
        val index = parts.indexOfFirst { it is ResponsePartMarkdown && it.value.id == delta.partId }

        val nextParts =
            if (index >= 0) {
                val existing = parts[index] as ResponsePartMarkdown
                val merged = existing.value.copy(content = existing.value.content + delta.content)
                parts.toMutableList().also { it[index] = ResponsePartMarkdown(merged) }
            } else {
                parts +
                    ResponsePartMarkdown(
                        MarkdownResponsePart(
                            kind = ResponsePartKind.MARKDOWN,
                            id = delta.partId,
                            content = delta.content,
                        ),
                    )
            }

        return chat.copy(activeTurn = active.copy(responseParts = nextParts))
    }

    private fun applySnapshot(snapshot: Snapshot) {
        when (val state = snapshot.state) {
            is SnapshotState.Chat -> {
                chats[snapshot.resource] = state.value
                if (outboundChatUri == null) outboundChatUri = snapshot.resource
                publishTranscript()
            }
            is SnapshotState.Session -> {
                sessions[snapshot.resource] = state.value
                subscribeChatsOf(state.value)
            }
            else -> Unit
        }
    }

    private fun subscribeChatsOf(session: SessionState) {
        if (outboundChatUri == null) {
            outboundChatUri = session.defaultChat ?: session.chats.firstOrNull()?.resource
        }
        session.chats.forEach { subscribeChannel(it.resource) }
    }

    private fun sendInitialize() {
        val id = nextId.getAndIncrement()
        synchronized(ioLock) { pending[id] = Pending(PendingKind.Initialize) }
        val params =
            InitializeParams(
                channel = ROOT_CHANNEL,
                protocolVersions = SUPPORTED_PROTOCOL_VERSIONS,
                clientId = clientId,
                initialSubscriptions = listOf(ROOT_CHANNEL),
            )
        sendRpc(AhpCommands.initialize(id, params), InitializeParams.serializer())
    }

    private fun sendListSessions() {
        val id = nextId.getAndIncrement()
        synchronized(ioLock) { pending[id] = Pending(PendingKind.ListSessions) }
        sendRpc(
            AhpCommands.listSessions(id, ListSessionsParams(channel = ROOT_CHANNEL)),
            ListSessionsParams.serializer(),
        )
    }

    private fun subscribeChannel(channel: String) {
        val id: Long
        synchronized(ioLock) {
            if (!subscribedChannels.add(channel)) return
            if (readyTracking) awaitingReady.add(channel)
            id = nextId.getAndIncrement()
            pending[id] = Pending(PendingKind.Subscribe, channel)
        }
        sendRpc(AhpCommands.subscribe(id, SubscribeParams(channel = channel)), SubscribeParams.serializer())
    }

    private fun <P> sendRpc(request: JsonRpcRequest<P>, paramSerializer: KSerializer<P>) {
        webSocket?.send(Ahp.json.encodeToString(JsonRpcRequest.serializer(paramSerializer), request))
    }

    private fun publishTranscript() {
        _transcript.value = AhpTranscript.fromChats(chats.values)
    }

    private fun requestFor(endpoint: String): Request {
        val trimmed = endpoint.trim()
        val url =
            when {
                trimmed.startsWith("ws://") -> "http://" + trimmed.removePrefix("ws://")
                trimmed.startsWith("wss://") -> "https://" + trimmed.removePrefix("wss://")
                trimmed.startsWith("http://") || trimmed.startsWith("https://") -> trimmed
                else -> "http://$trimmed"
            }
        return Request.Builder().url(url).build()
    }

    companion object {
        private const val NORMAL_CLOSURE = 1000
        private const val PING_INTERVAL_SECONDS = 15L
        private const val ROOT_CHANNEL = "ahp-root://"
        private val SELECTABLE =
            setOf(
                ProgressStage.Connecting,
                ProgressStage.Initializing,
                ProgressStage.Listing,
                ProgressStage.CatalogReady,
                ProgressStage.ChatReady,
            )

        /**
         * OkHttp keeps a WebSocket that lost its peer (host restart, sleep, NAT drop)
         * in a half-open state indefinitely without keepalive, so the UI would stay
         * "connected" against a dead socket and never re-list sessions. A ping interval
         * makes OkHttp detect the dead peer and fire onFailure, flipping state to
         * Disconnected so the owner can reconnect.
         */
        fun defaultClient(): OkHttpClient =
            OkHttpClient
                .Builder()
                .pingInterval(
                    PING_INTERVAL_SECONDS,
                    TimeUnit.SECONDS,
                ).build()
    }
}
