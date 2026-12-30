package com.dot.companion

import com.dot.companion.model.SessionInfo
import com.dot.companion.model.UiMessage
import com.dot.companion.net.CatalogException
import com.dot.companion.net.CatalogHost
import com.dot.companion.net.ConnectionState
import com.dot.companion.net.Diagnostic
import com.dot.companion.net.DiscoveryProgress
import com.dot.companion.net.DiscoveryStage
import com.dot.companion.net.HostConnection
import com.dot.companion.net.HostProgress
import com.dot.companion.net.HostStatus
import com.dot.companion.net.ProgressStage
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.withContext
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Drives [ChatClient]'s discovery, merge, selection, send and teardown logic against a
 * fake [HostConnection] and a stubbed host-catalog fetch, so no real socket is involved.
 * An [UnconfinedTestDispatcher] makes every launch in the supplied scope
 * (including StateFlow collectors) run eagerly, so state is observable synchronously.
 */
@OptIn(ExperimentalCoroutinesApi::class)
class ChatClientTest {
    private val created = mutableListOf<Pair<String, FakeConnection>>()
    private val scope = TestScope(UnconfinedTestDispatcher())

    @After
    fun tearDown() {
        scope.cancel()
    }

    private fun factory(): (String) -> HostConnection =
        { endpoint -> FakeConnection().also { created += endpoint to it } }

    private fun client(fetch: suspend (String) -> List<CatalogHost>): ChatClient =
        ChatClient(scope, connectionFactory = factory(), fetchHosts = fetch)

    @Test
    fun `blank endpoint is a no-op`() {
        val chatClient = client { error("should not fetch") }
        chatClient.setEndpoint("   ")
        chatClient.connect()

        assertEquals(ConnectionState.Disconnected, chatClient.connectionState.value)
        assertTrue(created.isEmpty())
    }

    @Test
    fun `catalog with hosts opens one connection per host and merges sessions`() {
        val chatClient = client { listOf(CatalogHost("h1", 1001, "L1"), CatalogHost("h2", 1002, "L2")) }
        chatClient.setEndpoint("host:8770")
        chatClient.connect()

        assertEquals(2, created.size)
        assertEquals("host:8770/ws/1001", created[0].first)
        assertEquals("host:8770/ws/1002", created[1].first)
        assertTrue(created.all { it.second.started })

        created[0].second.sessionsFlow.value = listOf(SessionInfo("r1", "T1"))
        created[1].second.sessionsFlow.value = listOf(SessionInfo("r2", "T2"))

        val merged = chatClient.sessions.value
        assertEquals(listOf("r1", "r2"), merged.map { it.resource })
        assertEquals(SessionInfo("r1", "T1", hostId = "h1", hostLabel = "L1"), merged[0])
        assertEquals(SessionInfo("r2", "T2", hostId = "h2", hostLabel = "L2"), merged[1])
        assertEquals(DiscoveryProgress(DiscoveryStage.Catalogue, hostCount = 2), chatClient.discovery.value)
    }

    @Test
    fun `connection state reflects the strongest host state`() {
        val chatClient = client { listOf(CatalogHost("h1", 1001, "L1"), CatalogHost("h2", 1002, "L2")) }
        chatClient.setEndpoint("host:8770")
        chatClient.connect()

        created[0].second.stateFlow.value = ConnectionState.Connecting
        assertEquals(ConnectionState.Connecting, chatClient.connectionState.value)

        created[1].second.stateFlow.value = ConnectionState.Connected
        assertEquals(ConnectionState.Connected, chatClient.connectionState.value)

        created[0].second.stateFlow.value = ConnectionState.Disconnected
        created[1].second.stateFlow.value = ConnectionState.Disconnected
        assertEquals(ConnectionState.Disconnected, chatClient.connectionState.value)
    }

    @Test
    fun `empty catalog stays disconnected and opens no connection`() {
        val chatClient = client { emptyList() }
        chatClient.setEndpoint("host:8770")
        chatClient.connect()

        assertEquals(ConnectionState.Disconnected, chatClient.connectionState.value)
        assertEquals(DiscoveryProgress(DiscoveryStage.Empty), chatClient.discovery.value)
        assertTrue(created.isEmpty())
    }

    @Test
    fun `catalog failure falls back to a single direct connection`() {
        val chatClient = client { throw IllegalStateException("no /hosts here at user:secret@host") }
        chatClient.setEndpoint("direct:9000")
        chatClient.connect()

        assertEquals(1, created.size)
        assertEquals("direct:9000", created[0].first)
        assertTrue(created[0].second.started)

        val fallback = Diagnostic("GET /hosts", "IllegalStateException")
        assertEquals(
            DiscoveryProgress(DiscoveryStage.DirectFallback, diagnostic = fallback),
            chatClient.discovery.value,
        )
    }

    @Test
    fun `catalogue exception diagnostic is kept for the direct fallback`() {
        val chatClient = client { throw CatalogException("GET /hosts", "HTTP 404") }
        chatClient.setEndpoint("direct:9000")
        chatClient.connect()

        assertEquals(listOf("direct:9000"), created.map { it.first })
        assertEquals(Diagnostic("GET /hosts", "HTTP 404"), chatClient.discovery.value.diagnostic)
    }

    @Test
    fun `partial host failure remains visible`() {
        val chatClient = client { listOf(CatalogHost("h1", 1001, "L1"), CatalogHost("h2", 1002, "L2")) }
        chatClient.setEndpoint("host:8770")
        chatClient.connect()

        val ready = HostProgress(ProgressStage.CatalogReady)
        val failed =
            HostProgress(ProgressStage.Failed, ProgressStage.Connecting, Diagnostic("websocket", "ConnectException"))
        created[0].second.progressFlow.value = ready
        created[0].second.sessionsFlow.value = listOf(SessionInfo("r1", "T1"))
        created[1].second.progressFlow.value = failed

        assertEquals(
            listOf(HostStatus("h1", "L1", ready), HostStatus("h2", "L2", failed)),
            chatClient.hostProgress.value,
        )
        assertEquals(listOf("r1"), chatClient.sessions.value.map { it.resource })
    }

    @Test
    fun `selectSession routes transcript and selects on the owning connection`() {
        val chatClient = client { listOf(CatalogHost("h1", 1001, "L1"), CatalogHost("h2", 1002, "L2")) }
        chatClient.setEndpoint("host:8770")
        chatClient.connect()

        chatClient.selectSession(SessionInfo("r2", "T2", hostId = "h2", hostLabel = "L2"))
        assertEquals("r2", chatClient.selectedSession.value)
        assertEquals("r2", created[1].second.selected)
        assertNull(created[0].second.selected)

        val rows = listOf(UiMessage("m1", "assistant", "hi", streaming = false, kind = "markdown"))
        created[1].second.transcriptFlow.value = rows
        assertEquals(rows, chatClient.messages.value)
    }

    @Test
    fun `selectSession falls back to first connection for an unknown host`() {
        val chatClient = client { listOf(CatalogHost("h1", 1001, "L1")) }
        chatClient.setEndpoint("host:8770")
        chatClient.connect()

        chatClient.selectSession(SessionInfo("r9", "T9", hostId = "missing"))
        assertEquals("r9", created[0].second.selected)
    }

    @Test
    fun `selectSession is a no-op without connections`() {
        val chatClient = client { emptyList() }
        chatClient.selectSession(SessionInfo("r1", "T1"))
        assertNull(chatClient.selectedSession.value)
    }

    @Test
    fun `send trims and forwards to the active connection and ignores blank`() {
        val chatClient = client { listOf(CatalogHost("h1", 1001, "L1"), CatalogHost("h2", 1002, "L2")) }
        chatClient.setEndpoint("host:8770")
        chatClient.connect()
        chatClient.selectSession(SessionInfo("r2", "T2", hostId = "h2"))

        chatClient.send("   ")
        chatClient.send("  hello  ")
        assertTrue(created[0].second.sent.isEmpty())
        assertEquals(listOf("hello"), created[1].second.sent)
    }

    @Test
    fun `send without an active connection does nothing`() {
        val chatClient = client { emptyList() }
        chatClient.send("hello")
        assertTrue(created.isEmpty())
    }

    @Test
    fun `enqueue reports only the connection queue result`() {
        val chatClient = client { listOf(CatalogHost("h1", 1001, "L1")) }
        assertFalse(chatClient.enqueue("hello"))

        chatClient.setEndpoint("host:8770")
        chatClient.connect()
        chatClient.selectSession(SessionInfo("r1", "T1", hostId = "h1"))
        val connection = created.single().second

        assertFalse(chatClient.enqueue("  "))
        assertTrue(chatClient.enqueue("  hello  "))

        connection.accepts = false
        assertFalse(chatClient.enqueue("rejected"))
        assertEquals(listOf("hello"), connection.sent)
    }

    @Test
    fun `disconnect cancels pending discovery and resets published state`() {
        val gate = CompletableDeferred<List<CatalogHost>>()
        var call = 0
        val chatClient =
            client {
                if (call++ == 0) withContext(NonCancellable) { gate.await() } else listOf(CatalogHost("h1", 1001, "L1"))
            }

        chatClient.setEndpoint("host:8770")
        chatClient.connect()
        assertEquals(DiscoveryStage.Fetching, chatClient.discovery.value.stage)

        chatClient.disconnect()
        gate.complete(listOf(CatalogHost("h0", 1000, "L0")))
        assertTrue(created.isEmpty())
        assertEquals(DiscoveryProgress(), chatClient.discovery.value)
        assertEquals(ConnectionState.Disconnected, chatClient.connectionState.value)

        chatClient.connect()
        chatClient.selectSession(SessionInfo("r1", "T1", hostId = "h1"))
        val connection = created.single().second
        connection.stateFlow.value = ConnectionState.Connected
        connection.sessionsFlow.value = listOf(SessionInfo("r1", "T1"))
        connection.transcriptFlow.value = listOf(UiMessage("m1", "assistant", "hi", streaming = false))

        chatClient.disconnect()
        connection.sessionsFlow.value = listOf(SessionInfo("stale", "Stale"))
        connection.progressFlow.value = HostProgress(ProgressStage.ChatReady)
        connection.transcriptFlow.value = listOf(UiMessage("stale", "assistant", "stale", streaming = true))

        assertTrue(connection.closed)
        assertEquals("host:8770", chatClient.endpoint.value)
        assertEquals(ConnectionState.Disconnected, chatClient.connectionState.value)
        assertEquals(DiscoveryProgress(), chatClient.discovery.value)
        assertTrue(chatClient.hostProgress.value.isEmpty())
        assertTrue(chatClient.messages.value.isEmpty())
        assertTrue(chatClient.sessions.value.isEmpty())
        assertNull(chatClient.selectedSession.value)
        assertFalse(chatClient.enqueue("late"))
        assertTrue(scope.isActive)
    }

    @Test
    fun `switchSession reconnects and closes the previous connections`() {
        val chatClient = client { listOf(CatalogHost("h1", 1001, "L1")) }
        chatClient.setEndpoint("host:8770")
        chatClient.connect()
        val first = created[0].second

        chatClient.switchSession()
        assertTrue(first.closed)
        assertEquals(2, created.size)
        assertFalse(created[1].second.closed)
    }

    @Test
    fun `a stale in-flight discovery is discarded on reconnect`() {
        var call = 0
        val gate = CompletableDeferred<List<CatalogHost>>()
        val chatClient =
            ChatClient(
                scope,
                connectionFactory = factory(),
                fetchHosts = {
                    if (call++ == 0) gate.await() else listOf(CatalogHost("h2", 2002, "L2"))
                },
            )
        chatClient.setEndpoint("host:8770")
        chatClient.connect()
        chatClient.connect()

        gate.complete(listOf(CatalogHost("h1", 1001, "L1")))

        assertEquals(1, created.size)
        assertEquals("host:8770/ws/2002", created[0].first)
    }

    @Test
    fun `close tears down open connections`() {
        val chatClient = client { listOf(CatalogHost("h1", 1001, "L1")) }
        chatClient.setEndpoint("host:8770")
        chatClient.connect()
        val connection = created[0].second

        chatClient.close()
        assertTrue(connection.closed)
        assertTrue(scope.isActive)
    }

    @Test
    fun `non-cancellable stale discovery cannot open a connection after replacement`() {
        var call = 0
        val gate = CompletableDeferred<List<CatalogHost>>()
        val chatClient =
            client {
                if (call++ == 0) {
                    withContext(NonCancellable) { gate.await() }
                } else {
                    listOf(CatalogHost("h2", 2002))
                }
            }
        chatClient.setEndpoint("host:8770")
        chatClient.connect()
        chatClient.connect()
        gate.complete(listOf(CatalogHost("h1", 1001)))

        assertEquals(listOf("host:8770/ws/2002"), created.map { it.first })
    }

    @Test
    fun `replacement and close cancel suspended discovery without cancelling owner scope`() {
        for (replace in listOf(false, true)) {
            var cancelled = false
            var call = 0
            val gate = CompletableDeferred<List<CatalogHost>>()
            val chatClient =
                client {
                    try {
                        if (call++ == 0) gate.await() else emptyList()
                    } catch (failure: CancellationException) {
                        cancelled = true
                        throw failure
                    }
                }
            chatClient.setEndpoint("host:8770")
            chatClient.connect()
            assertFalse(cancelled)

            if (replace) chatClient.connect() else chatClient.close()

            assertTrue(cancelled)
            assertTrue(scope.isActive)
            assertTrue(created.isEmpty())
        }
    }

    @Test
    fun `replacement and close stop collecting old connection flows`() {
        for (replace in listOf(false, true)) {
            val chatClient = client { listOf(CatalogHost("h1", 1001)) }
            chatClient.setEndpoint("host:8770")
            chatClient.connect()
            chatClient.selectSession(SessionInfo("r1", "T1", hostId = "h1"))
            val old = created.last().second
            old.sessionsFlow.value = listOf(SessionInfo("r1", "T1"))
            old.stateFlow.value = ConnectionState.Connected
            old.transcriptFlow.value = listOf(UiMessage("m1", "assistant", "old", streaming = false))

            if (replace) chatClient.switchSession() else chatClient.close()

            val before = Triple(chatClient.connectionState.value, chatClient.sessions.value, chatClient.messages.value)
            old.sessionsFlow.value = listOf(SessionInfo("stale", "Stale"))
            old.stateFlow.value = ConnectionState.Connecting
            old.transcriptFlow.value = listOf(UiMessage("stale", "assistant", "stale", streaming = true))

            assertEquals(
                before,
                Triple(chatClient.connectionState.value, chatClient.sessions.value, chatClient.messages.value),
            )
            assertEquals(0, old.sessionsFlow.subscriptionCount.value)
            assertEquals(0, old.stateFlow.subscriptionCount.value)
            assertEquals(0, old.transcriptFlow.subscriptionCount.value)
            assertTrue(old.closed)
            assertTrue(scope.isActive)
            chatClient.close()
        }
    }

    @Test
    fun `UiMessage defaults kind to message`() {
        val msg = UiMessage("i1", "user", "hi", streaming = false)
        assertEquals("message", msg.kind)
    }

    private class FakeConnection : HostConnection {
        val stateFlow = MutableStateFlow(ConnectionState.Disconnected)
        val progressFlow = MutableStateFlow(HostProgress())
        val transcriptFlow = MutableStateFlow<List<UiMessage>>(emptyList())
        val sessionsFlow = MutableStateFlow<List<SessionInfo>>(emptyList())
        override val state: StateFlow<ConnectionState> = stateFlow
        override val progress: StateFlow<HostProgress> = progressFlow
        override val transcript: StateFlow<List<UiMessage>> = transcriptFlow
        override val availableSessions: StateFlow<List<SessionInfo>> = sessionsFlow
        var accepts = true
        var started = false
        var closed = false
        var selected: String? = null
        val sent = mutableListOf<String>()

        override fun start() {
            started = true
        }

        override fun close() {
            closed = true
        }

        override fun send(text: String): Boolean {
            if (accepts) sent.add(text)
            return accepts
        }

        override fun selectSession(resource: String) {
            selected = resource
        }
    }
}
