# ADR-0006: External mouse and keyboard - what the games already do

- **Status:** Proposed (investigation). Everything under *Verified facts* is **static analysis** of the 2.7.3.2
  (BG:EE, arm64-v8a) and PST 3.2.2.0 (arm64-v8a) APKs; nothing was executed on a device. **No hook is decided
  here**: the reported symptoms have no proven root cause yet, so this ADR narrows the search and defines the
  device tests that decide it.
- **Date:** 2026-12-12
- **Deciders:** project maintainer
- **Relates to:** ADR-0001 (hooking mechanism), ADR-0004 (client API), ADR-0005.

## Context

The maintainer reports that, with an external mouse and keyboard attached, the Android builds do not behave
like their desktop counterparts. Observed symptoms (reported, **not yet reproduced or measured by us**):
(S1) missing or wrong cursor, (S2) no hover/tooltips, (S3) right-click and/or wheel broken, (S4) keyboard
shortcuts and/or edge scrolling broken.

Question for this ADR: is the input path missing from the games (then a hook has to add it), or present but
mis-configured or filtered (a smaller fix), or present and working (then the cause is elsewhere)?

## Method (reproducible)

Native side: `tools/analyze_lib.py` (read-only, library read from the APK into a `memfd`). In the examples,
`$AL` stands for `python3 tools/analyze_lib.py --game <name> --apk-version <v> --abi arm64-v8a`.
Java side: `dexdump -d` from the Android SDK build-tools in the dev shell, run over `classes*.dex`
(the SDL classes are in `classes3.dex` in both APKs). Addresses are virtual addresses of one build, quoted only
as evidence; no hook may depend on them (ADR-0001 §3).

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | Both games statically link the **same SDL2 fork revision** `hg-10001:e12c38730512`; the library embeds the source path of its Android backend file `SDL_androidtouch.c` (a different build tree per game). | `$AL strings 'hg-[0-9]'` (2.7.3.2 `0x382042`, PST `0x3f95d0`); `SDL_GetRevision` (2.7.3.2 `0x540b68`) returns that string |
| 2 | The native JNI entry points of SDL's Android layer are exported in both builds, among them `onNativeMouse`, `onNativeKeyDown`, `onNativeKeyUp`, `onNativeTap`, `onNativePan`, `onNativeKeyboardFocusLost`. | `$AL symbols '^Java_org_libsdl_app'` |
| 3 | Java `SDLGenericMotionListener_API12.onGenericMotion` forwards to `onNativeMouse` **only when `MotionEvent.getSource()` equals `0x2002` (`SOURCE_MOUSE`)**: action 7 (`ACTION_HOVER_MOVE`) with `getX/getY`, action 8 (`ACTION_SCROLL`) with axes 10 (`AXIS_HSCROLL`) and 9 (`AXIS_VSCROLL`). Sources `0x201`, `0x401`, `0x01000010` go to the joystick handler. Any other source (e.g. a relative mouse, `0x20004`, or a touchpad) returns `false`. The PST class has the identical filter. | `dexdump -d classes3.dex`, method `SDLGenericMotionListener_API12.onGenericMotion` (2.7.3.2 and PST) |
| 4 | Java `SDLSurface.onTouch`: when the source is `0x2002` it obtains the button state by reflection (`getButtonState`) and calls `onNativeMouse`; the remaining code path calls `SDLActivity.onNativeTouch` (finger events) - its exact branch conditions were not fully decoded. | `dexdump -d classes3.dex`, `SDLSurface.onTouch` (2.7.3.2) |
| 5 | Java `SDLSurface.onKey` forwards hardware keys to `onNativeKeyDown/Up`; for printing keys with Ctrl released it also commits the character to the `DummyEdit` input connection (text input). Ctrl is forwarded as key code `0x71` (`KEYCODE_CTRL_LEFT`). | `dexdump -d classes3.dex`, `SDLSurface.onKey` (2.7.3.2) |
| 6 | Neither `requestPointerCapture` nor `setPointerIcon` is called from any `org/libsdl/app/*` class of the 2.7.3.2 APK (`requestPointerCapture` appears nowhere in `classes*.dex`). | `strings -a classes*.dex \| grep` and `dexdump -d` over `org/libsdl/app/*` |
| 7 | The hint **`SDL_ANDROID_SEPARATE_MOUSE_AND_TOUCH`** has exactly two ADRP+ADD code references in each library and no relocated pointer: an `SDL_AddHintCallback` registration and an `SDL_DelHintCallback` removal, in SDL's Android touch init/quit code. Within what was checked (those references, the relocation table, and the strings of all `classes*.dex` of both APKs) nothing sets it; a set through a computed string is not excluded. | `$AL xrefs --string SDL_ANDROID_SEPARATE_MOUSE_AND_TOUCH` (2.7.3.2: `0x5bf650`, `0x5bf760`; PST: `0x668840`, `0x668950`); `relocs '38cd73'` (2.7.3.2) and `relocs '405273'` (PST) -> 0; `strings -a classes*.dex \| grep SEPARATE_MOUSE` -> 0 in both APKs |
| 8 | `CChitin::ProcessEvents()` (exported; 3776 B in 2.7.3.2, 3764 B in PST) drains `SDL_PollEvent` and compares the event type against: `0x300/0x301` key down/up, `0x303` text input, `0x400` mouse motion, `0x401/0x402` mouse button down/up (button index compared with 1, 2, 3), `0x200` window events, `0x100-0x102` (SDL quit/app lifecycle range), plus `0x806/0x807` (not standard SDL types; fork-specific). Mouse positions go through `CVidMode::mouseToScreen(int,int)`. | `$AL disasm --symbol "CChitin::ProcessEvents()"`, `cmp w8, #0x400/#0x401/#0x301/#0x303` etc. (2.7.3.2 `0x935108-0x935428`) |
| 9 | In the same function, event `0x806` triggers `SDL_FlushEvent(0x401)` and `SDL_FlushEvent(0x700)` (pending mouse-button-down and finger-down events are dropped). `SDL_ShowCursor(1)` followed by `SDL_SetCursor(NULL)` is executed at `0x935ce0` in another branch. What `0x806` is and which event reaches the cursor branch (`0x935cd0` stores 1 into `this+0x194`, `0x935cdc` shows the cursor and clears that field; both are entered from a second, undecoded dispatch) are **not** known. | `disasm` of `0x935134-0x935158` and `0x935cdc-0x935cf0` |
| 10 | `0x403` (`SDL_MOUSEWHEEL`) **is** consumed by `ProcessEvents`: the `0x400..0x403` jump table (halfwords at `0x3c67cc`, base `0x93537c`) sends `0x400` to `0x93537c` (motion), `0x401` to `0x9357a8`, `0x402` to `0x9354e0` (buttons) and `0x403` to `0x935768`, which, if a virtual call on the screen object (vtable `+0x140`) allows it, calls vtable `+0x148` of the object at `this+0x218` with a direction derived from the sign of the event's y value. Whether this path (rather than the exported `CChitin::AddToMouseWheelQueue`, which has no ADRP reference; calls to exports use PLT `bl`, so that proves nothing) is the one used is unverified. | `$AL disasm --symbol "CChitin::ProcessEvents()"` (2.7.3.2 `0x935360-0x935378`, `0x935768-0x9357a4`); table read from the library bytes |
| 11 | The engine has its own software/hardware pointer path (`CVidMode::RenderHWPointerImage`, `CVidMode::GetPointer`, `SDL_CreateSystemCursor`, `SDL_ShowCursor`, `SDL_SetRelativeMouseMode`, `SDL_CaptureMouse` are present) and a "Keyboard Scroll Speed" option string exists, so cursor drawing and keyboard scrolling exist in the engine. | `$AL symbols`, `$AL strings 'Keyboard Scroll Speed'` (2.7.3.2 `0x37412e`) |

## Interpretation (what is and is not established)

- **Established:** mouse hover, buttons, wheel (Java side) and keyboard keys reach SDL, and the engine's event loop
  consumes SDL mouse motion, left/middle/right buttons (fact 8), wheel (fact 10) and key events. A *missing input path* is therefore **not** the explanation for S1-S4 at the
  level of "nothing is wired".
- **Not established:** every concrete root cause. Candidates that the evidence leaves open and that a device test
  can separate:
  1. *Source filter (fact 3).* Pointers that Android reports with a source other than `SOURCE_MOUSE`
     (touchpad, relative/captured pointer, some Bluetooth/DeX/Chromebook stacks) are dropped in Java. Fixing that
     needs a Java/dex change, which is outside ADR-0001's mechanism and needs a separate decision.
  2. *Touch-derived mouse events (fact 7).* With the hint unset, SDL's Android touch code may still turn finger
     input into mouse events; the semantics of the hint in this fork are **not verified** (callback at
     `0x5bf6ac` not decoded). If touch and mouse are mixed, a loader-side `SDL_SetHint` would be a native fix.
  3. *Engine state (facts 8-11).* Cursor, hover and wheel behaviour may be gated by engine variables (touch UI
     mode, `0x806` handling). That needs targeted disassembly guided by the device results.

## Decision

1. **No hook is added by this ADR.** A hook for a gap that was not reproduced would be a guess (project rule 1).
2. Record the facts above and run the device checklist below; the result selects among candidates 1-3.
3. Preferred remedies, in order, once a gap is proven: (a) a native `SDL_SetHint` from the loader constructor
   (no dex change); (b) a hook on `CChitin::ProcessEvents` or `SDL_PollEvent` through the client API (ADR-0004,
   AArch64 backend); (c) a dex edit by the patcher, only with a new ADR and explicit maintainer sign-off.

## Device checklist (to run on a real device; report the answers, do not guess)

Use one 2.7.3.2 game and PST. Note the Android version, the device and how the mouse/keyboard are attached
(USB-C, Bluetooth, DeX/desktop mode). Capture `adb logcat -b all` (unfiltered; the SDL fork's log tag is not known, the loader uses the tag `InfinityLoader` and EEex `EEex`, see EEex-Android `docs/PATCHING.md`) while testing, and save it.

| Step | Do | Record |
| --- | --- | --- |
| A | Attach only the mouse, open the main menu, move the mouse without clicking. | Which cursor is drawn (none, Android arrow, in-game cursor)? Do menu items highlight on hover? |
| B | Left-click, right-click, middle-click on a menu item and in the world. | Which clicks register? Does right-click behave as in the desktop game (e.g. order/inspect)? |
| C | Wheel in the world and in a scrolling list. | Does the area scroll/zoom, does the list scroll? |
| D | Move the pointer to the screen edges in the world. | Does the view scroll? |
| E | Attach only the keyboard; press Space, Esc, arrow keys, `Q`/`W`, then type a name in a text field. | Which keys act in the game? Does the on-screen keyboard still appear for text fields? |
| F | Repeat A-D with the mouse as a touchpad/relative device if the setup allows (note which). | Same observations. |
| G | **Primary:** during A-D run `adb shell dumpsys input` and copy the `Sources:` line of the pointer and keyboard devices. | The hexadecimal source value; candidate 1 compares it with `0x2002` (`SOURCE_MOUSE`). |

## Pending

- All device results above; each symptom S1-S4 stays *reported, unconfirmed* until then.
- Decode the SDL fork's hint callback (`0x5bf6ac`) and the `0x806/0x807` events; find the caller of
  `AddToMouseWheelQueue` (PLT `bl`, not visible to `xrefs`); decode the second dispatch that reaches `0x935cd0`/`0x935cdc`.
- Repeat the native analysis for armeabi-v7a, x86 and x86_64 before any hook is written for them (only arm64 has a hook backend).
- PST: the Java classes were compared only for the `onGenericMotion` filter (fact 3); the remaining Java facts were taken from 2.7.3.2.

## Consequences

Nothing ships from this ADR except knowledge and a test plan. The ROADMAP gains a Milestone 1 item that blocks
on the device results, so no work is spent on a hook until a gap is demonstrated.
