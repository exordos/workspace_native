# Native message animations

In the Native client, open **Appearance → Message animations** to turn the
effects on or off. The choice is stored on the device and defaults to enabled.
On Linux, Native also uses the reduced-motion preference from the XDG desktop
portal when the portal provides it.

At the bottom of a conversation, a sent message starts outside the clipped
viewport at the composer edge. It enters as the visible history moves up,
including when realtime delivers it before the send is verified. Incoming
messages also move the visible history up. The motion takes 155 ms. Reading
earlier messages, loading a history page, switching topics and updating an
existing message do not start an entrance animation.

When a visible deletion is confirmed, the client captures the rendered bubble.
For messages extending beyond the chat viewport, it keeps only the visible area.
Its pixels dissolve from left to right with staggered release times. Fine
grains drift upward and fade over 950 ms. A failed deletion leaves the row
in place. A duplicate deletion has no effect after the row is gone. The
temporary image lives in memory and is discarded when the effect ends or the
user changes conversations. Telegram Desktop's snapshot-before-removal method
was used as a visual reference.
[Telegram Desktop effect controller](https://github.com/telegramdesktop/tdesktop/blob/dev/Telegram/SourceFiles/ui/effects/thanos_effect_controller.cpp)

The [window test](../packages/native/tests/native-window-chat-motion-test.cpp)
drives the composer, delivers realtime changes and checks intermediate
animation frames under a window manager. The settings test covers persistence
and resetting to the default.
