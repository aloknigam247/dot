# dot companion (Android)

A minimal Android client that connects to Microsoft [Agent Host Protocol](https://microsoft.github.io/agent-host-protocol/)
(AHP) servers over a WebSocket and mirrors their chat sessions: it subscribes to every session and
chat on each host, renders the transcript, and streams assistant replies live as they arrive.

The application ID is `com.dot.companion`. Preferences from other application IDs are not imported.
Its launcher uses the [at-rest owl](../common/icons/owl_idle.svg).

It points at a **cptower** multiplexer rather than a single AHP host: cptower
discovers every live Copilot AHP host on a machine and exposes them behind one port, and the app
merges all of their sessions into one picker.

## What it does

- Connects to a cptower endpoint (`host:port`, or a full `ws://` / `wss://` URL) you type into the
  top bar.
- Fetches cptower's `GET /hosts` catalog and opens one connection per advertised host at
  `/ws/<port>`. If the endpoint is not a cptower instance (no `/hosts`), it falls back to a single
  direct connection to the endpoint itself.
- Runs the AHP handshake per host — `initialize` → `listSessions` → `subscribe` to each session, then
  to each of its chats — and folds the `chat` action stream through the canonical AHP reducers.
- Merges every host's sessions into one picker, each entry tagged with its host label; selecting one
  scopes the transcript to that host's session.
- Renders the transcript for the selected chat: the user prompt that started each turn, followed by
  the assistant reply. Markdown response parts render as text; every other AHP part kind (reasoning,
  tool calls, input requests, errors, notifications, resources) is currently dumped as a labeled JSON
  block so its raw content is visible pending dedicated UI.
- Sends what you type as a new turn (`chat/turnStarted` dispatched to the default chat).

The wire types, reducers, and JSON-RPC helpers come from the official Kotlin client
(`com.microsoft.agenthostprotocol:agent-host-protocol`). The Android-free `chat_client` JVM module supplies the
OkHttp WebSocket transport, the reactive handshake/subscription driver (`ChatClient`), and the transcript projection;
the `app` module adapts it to Android (`ChatViewModel`, logging) and renders it with Compose. The `chat_cli` module
drives the same `chat_client` from a Windows console executable, `dot_chat.exe`
(see [Windows console client](#windows-console-client)).

## Layout

```
android/
  settings.gradle.kts, build.gradle.kts, gradle.properties
  graalvm.properties                  # pinned GraalVM archive URL, SHA-256, and native-image version
  chat_cli/                           # Windows console client (dot_chat.exe) over chat_client
    build.gradle.kts                  # application, nativeCompile, nativeSmokeTest
    src/main/kotlin/com/dot/companion/cli/
      ChatCli.kt                      # commands, live transcript rendering, shared cleanup
      Main.kt
    src/test/kotlin/com/dot/companion/cli/
      ChatCliTest.kt                  # command and lifecycle tests on the JVM
      NativeSmokeTest.kt              # native executable against controlled HTTP/WebSocket/TLS peers
  chat_client/                        # pure JVM library, no Android dependencies
    build.gradle.kts
    src/main/java/com/dot/companion/
      model/SessionInfo.kt            # a selectable session, tagged with its cptower host
      model/UiMessage.kt              # one rendered transcript row
      net/  ConnectionState.kt        # Disconnected / Connecting / Connected
            AhpConnection.kt          # OkHttp WebSocket + JSON-RPC driver + AHP state mirror
            ChatLogger.kt             # error-logging seam supplied by the host platform
            HostCatalog.kt            # fetches cptower's GET /hosts catalog
            HostConnection.kt         # one host's connection surface consumed by ChatClient
            HostProgress.kt           # discovery / per-host progress stages and redacted diagnostics
      AhpTranscript.kt                # pure ChatState -> transcript projection
      ChatClient.kt                   # owns one connection per host, merges sessions + transcript
    src/test/java/com/dot/companion/  # client, transcript, and WebSocket protocol tests
  app/
    build.gradle.kts
    src/main/java/com/dot/companion/
      AndroidChatLogger.kt            # ChatLogger backed by android.util.Log
      ChatViewModel.kt                # ViewModel adapter over ChatClient
      ui/ChatScreen.kt                # Compose transcript + input + endpoint bar + session picker
      MainActivity.kt
    src/test/java/com/dot/companion/ChatViewModelTest.kt   # adapter forwarding + lifecycle
    src/debug/                        # debug-only cleartext network-security config
  scripts/
    build_chat_cli.ps1                # Windows native build wrapper (MSVC + pinned GraalVM)
    ensure_graalvm.ps1                # downloads, verifies, and caches the pinned GraalVM
    native_process_smoke.ps1          # isolated-console Ctrl+C helper for NativeSmokeTest
```

## Prerequisites (headless — no Android Studio)

- **JDK 17** — set `JAVA_HOME` to it.
- **Android SDK** (`cmdline-tools;latest` + `platforms;android-34` + `build-tools;35.0.0` + `platform-tools`)
  — set `ANDROID_HOME`, or write `android/local.properties` with `sdk.dir=<path>`.
- **Gradle** — not needed globally; use the committed `./gradlew` wrapper.

Example (PowerShell, matching this repo's dev setup):

```ps1
$env:JAVA_HOME    = "$env:LOCALAPPDATA\Java\jdk-17"
$env:ANDROID_HOME = "$env:LOCALAPPDATA\Android\Sdk"
```

`local.properties` is git-ignored (it holds a machine-specific absolute path). Create it once:

```ps1
"sdk.dir=$($env:ANDROID_HOME.Replace("\", "\\").Replace(":", "\:"))" | Set-Content android\local.properties
```

## Build & test

From `android/`:

```ps1
.\gradlew.bat test           # JVM unit tests for chat_client, chat_cli, and app
.\gradlew.bat assembleDebug  # -> app/build/outputs/apk/debug/app-debug.apk
.\gradlew.bat assembleRelease
```

Without signing inputs, `assembleRelease` produces `app\build\outputs\apk\release\app-release-unsigned.apk`.
Release builds use R8 and resource shrinking.

The app tracks the AHP client's Kotlin toolchain (Kotlin 2.3.21, Compose compiler applied via the
`org.jetbrains.kotlin.plugin.compose` plugin), so the newer-Kotlin AHP artifact is consumed directly
with no metadata-version workarounds.

### Local Android emulator (Windows x64)

Use `dot_lite` to validate Android UI, lifecycle, and device networking changes locally, not in CI. It starts with a
480x800 phone profile and an Android 11 (API 30) AOSP image without Google Play or Android Studio.

From `android\`, set these paths in PowerShell 7 for both setup and daily use:

```ps1
$env:ANDROID_HOME ??= "$env:LOCALAPPDATA\Android\Sdk"
$env:ANDROID_AVD_HOME ??= "$env:USERPROFILE\.android\avd"
$adb = "$env:ANDROID_HOME\platform-tools\adb.exe"
$emulator = "$env:ANDROID_HOME\emulator\emulator.exe"
```

**One-time setup:**

```ps1
$image = "system-images;android-30;default;x86_64"
$tools = "$env:ANDROID_HOME\cmdline-tools\latest\bin"
& "$tools\sdkmanager.bat" "emulator" $image
& $emulator -accel-check
```

If WHPX is not usable, check that firmware virtualization is enabled. To enable Windows Hypervisor Platform, run
`gsudo pwsh -NoProfile -Command "Enable-WindowsOptionalFeature -Online -FeatureName HypervisorPlatform -All -NoRestart"`.
Restart Windows if requested, then rerun `-accel-check`. Once it reports WHPX is usable, create the device:

```ps1
New-Item -ItemType Directory -Force $env:ANDROID_AVD_HOME | Out-Null
& "$tools\avdmanager.bat" create avd --name dot_lite --package $image --device "Nexus S"
& $emulator -list-avds
```

**Run and validate:** Start with two cores, 2048 MB of guest RAM, and no audio or snapshots. Add `-no-window` to
`$options` for headless checks; leave it out to interact with the app. The example uses a free port pair, 5556/5557.

```ps1
$serial = "emulator-5556"
$options = "-avd", "dot_lite", "-port", "5556", "-cores", "2", "-memory", "2048", "-gpu", "software",
           "-no-audio", "-no-boot-anim", "-no-snapshot"
Start-Process $emulator -ArgumentList $options
& $adb -s $serial wait-for-device
& $adb -s $serial emu avd name
& $adb -s $serial shell getprop sys.boot_completed
```

Confirm the name is `dot_lite` and rerun the last command until it prints `1`. Then install and launch:

```ps1
.\gradlew.bat :app:assembleDebug
if ($LASTEXITCODE -ne 0) { throw "Debug build failed" }
& $adb -s $serial install -r .\app\build\outputs\apk\debug\app-debug.apk
if ($LASTEXITCODE -ne 0) { throw "APK install failed" }
& $adb -s $serial shell am start -W -n com.dot.companion/.MainActivity
```

Look for `Status: ok` and exercise the changed behavior. For [cptower on the Windows host](#run-against-cptower),
enter `10.0.2.2:8770` in the debug app (`localhost` is the emulator itself).

**Debug:** Read the running app's logs, or attach the JDK debugger and enter `threads` to inspect it and `exit` to detach:

```ps1
$appPid = (& $adb -s $serial shell pidof -s com.dot.companion).Trim()
& $adb -s $serial logcat -d "--pid=$appPid"
$port = (& $adb -s $serial forward tcp:0 "jdwp:$appPid").Trim()
try {
    & "$env:JAVA_HOME\bin\jdb.exe" -connect "com.sun.jdi.SocketAttach:hostname=127.0.0.1,port=$port"
} finally {
    & $adb -s $serial forward --remove "tcp:$port"
}
```

Run `& $adb -s $serial emu kill` when finished to release CPU and RAM. The AVD and installed app remain for next time.

#### Match a phone's display

Reuse `dot_lite` to test the phone's resolution, layout width, and text size. For Wi-Fi, enable **Wireless debugging**
on the phone, tap **Pair device with pairing code**, and run `& $adb pair <ip>:<pairing-port>` locally. If the paired
phone does not appear in `& $adb devices -l`, use `& $adb connect <ip>:<connection-port>` from the main Wireless
debugging screen. The two ports are different.

Read the phone without changing it:

```ps1
& $adb devices -l
$phone = Read-Host "Phone serial from the device list (not the emulator)"
& $adb -s $phone shell wm size
& $adb -s $phone shell wm density
& $adb -s $phone shell settings get system font_scale
```

With the emulator stopped, edit `$env:ANDROID_AVD_HOME\dot_lite.avd\config.ini`: set `hw.lcd.width` and `hw.lcd.height`
from **Physical size**, and `hw.lcd.density` from **Physical density** (Android dpi, not advertised panel ppi).
For an on-screen navigation bar, set `hw.mainKeys = no`. Boot `dot_lite` and confirm its name as above.

Apply the phone's overrides **to the emulator only**. Use `reset` when no override is listed; use `1.0` if font scale
is `null`. For example:

```ps1
& $adb -s $serial shell wm size reset
& $adb -s $serial shell wm density 560
& $adb -s $serial shell settings put system font_scale 0.9
```

If the phone uses gesture navigation, select it on the emulator under **Settings > System > Gestures > System
navigation**. Compare `wm size`, `wm density`, `font_scale`, and `shell am get-config` on both devices; `w…dp` is the
layout width. Matching display metrics does not reproduce OxygenOS, the cutout, or OS-specific system bar insets.

## Versioning

See the repository's [independent component versioning](../common/AGENTS.md#versioning).

## Release signing

### Provision the certificate

Generate the release key on a trusted offline machine, outside the checkout. Choose your certificate subject when
`keytool` prompts. Use a strong password and retain an encrypted offline backup of the PKCS12 file and its credentials.
Keep this signing identity for future updates; a different key cannot update an installed APK.

```ps1
$keystore = "D:\private\dot-android-release.p12"
keytool -genkeypair -keystore $keystore -storetype PKCS12 -alias dot-android-release `
  -keyalg RSA -keysize 4096 -sigalg SHA256withRSA -validity 10000
```

Do not put keystores, passwords, or their base64 encoding in the repository, command-line arguments, logs, or artifacts.

Create the GitHub Environment **`android-release`** with required reviewers, block administrator bypass, and allow
deployments only from tags matching `android-v*`. The tag pusher (the `RELEASE_TOKEN` identity) triggers the job, so
enable prevent self-review only when another reviewer can approve. Restrict creation/update/deletion of those tags to
the release identity with a repository ruleset. Reviewers must verify the tag commit belongs to `main` and the workflow
is trusted.

| Environment setting | Value |
| --- | --- |
| Secret `ANDROID_KEY_ALIAS` | Keystore alias |
| Secret `ANDROID_KEY_PASSWORD` | Key password (same as the store password for this PKCS12 file) |
| Secret `ANDROID_KEYSTORE_BASE64` | Base64 encoding of the entire PKCS12 file |
| Secret `ANDROID_KEYSTORE_PASSWORD` | Keystore password |

Transfer the key through a trusted channel to an authenticated provisioning machine. To populate the file secret
without printing it or writing an encoded copy:

```ps1
[Convert]::ToBase64String([IO.File]::ReadAllBytes($keystore)) |
  gh secret set ANDROID_KEYSTORE_BASE64 --env android-release --repo aloknigam247/dot
```

Use GitHub's masked secret entry for the remaining credentials. Keep the original offline; remove any provisioning copy.

### Protected tag builds

The [Android release workflow](../.github/workflows/android-release.yml) signs only stable tags matching `versionName`
on commits reachable from `main`. Tests run in ordinary Android CI, not on release tags.

The workflow publishes the signed `dot.apk` on the matching `android-v*`
[GitHub Release](https://github.com/aloknigam247/dot/releases).

### Local signing

On a trusted machine, set these environment variables from your secret manager before running Gradle. Never use the
production key for routine development; use a disposable test key to exercise the signing configuration.

| Variable | Value |
| --- | --- |
| `DOT_ANDROID_KEY_ALIAS` | Keystore alias |
| `DOT_ANDROID_KEY_PASSWORD` | Key password |
| `DOT_ANDROID_KEYSTORE` | Absolute PKCS12 path outside the checkout |
| `DOT_ANDROID_KEYSTORE_PASSWORD` | Keystore password |

```ps1
.\gradlew.bat --no-daemon --no-configuration-cache assembleRelease -Pdot.signing.required=true
```

The signed output is `app\build\outputs\apk\release\dot.apk`. Missing or partial signing inputs fail when
signing is required; partial inputs also fail ordinary builds. Clear the signing variables to return to unsigned builds.
Do not enable Gradle configuration caching or verbose/debug logging for builds using a private signing key.

### Install on a device

Download `dot.apk` from the Android release and set `$apk` to its absolute path:

```ps1
& "$env:ANDROID_HOME\platform-tools\adb.exe" install -r $apk
& "$env:ANDROID_HOME\platform-tools\adb.exe" shell am start -n com.dot.companion/.MainActivity
```

An existing debug-signed installation must be removed before installing this APK; uninstalling erases its local data.
Use a TLS-enabled `wss://` cptower/AHP endpoint with a certificate trusted by the device (release builds reject
cleartext).

## Run against cptower

Start the cptower multiplexer on the host machine (a separate host-side tool); it listens on
`0.0.0.0:8770` by default and discovers every live Copilot AHP host. Install and launch the app on a
USB-debugging device on the same network:

```ps1
$adb = "$env:ANDROID_HOME\platform-tools\adb.exe"
& $adb install -r app\build\outputs\apk\debug\app-debug.apk
& $adb shell am start -n com.dot.companion/.MainActivity
```

In the app, set the endpoint to `<HOST-LAN-IP>:8770` and Connect. The session picker lists every
session across all discovered hosts; pick one and its transcript appears and updates live. Typing a
message and Send starts a new turn. Pointing the endpoint straight at a single AHP host (no cptower)
also works via the direct-connection fallback.

## Windows console client

`dot_chat.exe` is a GraalVM native executable that runs the same discovery, handshake, selection, send, and streaming
path as the app from a console.

### Build

Prerequisites, in addition to the JDK 17 and Android SDK [prerequisites](#prerequisites-headless--no-android-studio):
Visual Studio (or Build Tools) with the MSVC x64 toolset and a Windows SDK.

From `android/`:

```ps1
pwsh -NoProfile -File .\scripts\build_chat_cli.ps1
```

Use the native build and smoke test for local/offline validation only; they are not part of CI.

This downloads the GraalVM pinned in `graalvm.properties` to `%LOCALAPPDATA%\dot\graalvm` (override with
`DOT_GRAALVM_CACHE`), verifies its checksum and `native-image` version, and builds and smoke-tests the executable with
MSVC and GraalVM set only for that child build; `JAVA_HOME` and `PATH` are unchanged. `-NativeHeap` (default `6g`)
and `-NativeThreads` (default `2`) bound the native compiler; a build is stopped after 30 minutes. Output:
`chat_cli\build\native\nativeCompile\dot_chat.exe`. Build and smoke reports (wall time, peak RSS, sizes, logs) go to
`chat_cli\build\reports\native\`.

### Run

```ps1
.\chat_cli\build\native\nativeCompile\dot_chat.exe
```

Type `help` for the command list. A typical session: `connect <HOST-LAN-IP>:8770`, `status` until hosts are
`CatalogReady`, `select <n>`, then `send <text>`; replies stream in while the prompt waits. `quit`, EOF, or Ctrl+C
closes every connection and exits. Endpoints take the same forms as the app.

`wss://` endpoints are verified against the CA bundle embedded at build time. For a private CA, pass a truststore:

```ps1
.\dot_chat.exe "-Djavax.net.ssl.trustStore=<path>.p12" "-Djavax.net.ssl.trustStorePassword=<password>"
```

## Cleartext note

The app talks plaintext `ws://` for LAN use. Cleartext is enabled **only** in the debug manifest
(`src/debug`) via a network-security config; the release manifest has no such allowance. Use `wss://`
against a TLS-terminating host for encrypted transport.
