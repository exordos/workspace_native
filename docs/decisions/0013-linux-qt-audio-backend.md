# Linux audio backend compatibility for Qt 6.10.2

**Status** Proposed.

**Context** On the Ubuntu 26.04.1 desktop in [#889](https://github.com/exordos/workspace_native/issues/889),
the published 0.59.2 build still crashes in Qt Multimedia's PipeWire audio
device enumeration after the first window is rendered. The lazy media viewer
from [#994](https://github.com/exordos/workspace_native/pull/994) removes one
early initializer. Other multimedia paths can still trigger the same backend.

**Decision** At Linux GUI entry, prefer Qt's PulseAudio backend with Qt 6.10.2
when a PulseAudio server is configured or the session exposes its Unix socket.
Keep any explicit `QT_AUDIO_BACKEND` selection, including an empty value. The updater restart drops the automatic
selection from the successor environment so the new runtime can evaluate its
own backend. Explicit selections are inherited.
Qt still selects the default backend on PipeWire-only sessions and on other
Qt versions. PipeWire's PulseAudio compatibility service works with this
setting and continues to provide the session's audio.

**Consequences** This is a process-local workaround for the affected Qt
runtime. It changes Qt Multimedia audio device selection for the app,
including its notification sounds and media viewer. The PulseAudio endpoint
check detects configured service availability without opening an audio stream.
Revisit this policy when upgrading the bundled Qt and verify the default
backend on the reporting desktop, including audio device discovery and playback.
