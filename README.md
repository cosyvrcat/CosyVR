<p align="center"><img src="doc/cosyvr/cover.jpg" alt="CosyVR Viewer: a cat in a VR headset relaxing on a beanbag, floating islands behind it" width="100%"></p>

# CosyVR Viewer

CosyVR Viewer is a Second Life viewer with native OpenXR support,
built on the Firestorm Viewer. Put on a headset and you see the world from your
avatar's own eyes, in stereo and at true scale. You walk, fly, teleport and chat with your
controllers, and the full viewer interface floats in front of you on a panel you can move.

> [!IMPORTANT]
> CosyVR Viewer is an independent, experimental project. It is **not affiliated with, endorsed by or
> supported by the Firestorm Project or Linden Lab**. Please do not ask Firestorm support for
> help with CosyVR Viewer; ask on the [CosyVR Discord server](https://discord.gg/jeeJfp7Rkk)
> instead.

This repository holds **source code only**. No builds are published here. To get the
ready-to-install viewer, see [Download](#download).

---

## Highlights

- **Native OpenXR.** No SteamVR or OpenVR layer is needed. CosyVR Viewer runs on any OpenXR runtime
  with OpenGL support. It is tested with Meta Quest 3 through Virtual Desktop.
- **Your avatar's eyes.** You get a first-person view at the avatar's eye height, with head
  tracking and the horizon kept level. An optional mode uses your own body height instead.
- **The whole viewer, in VR.** The full Firestorm interface appears on a curved panel that
  you can carry, resize and place. HUD attachments, pie menus, script dialogs and every
  floater work there.
- **Typing in VR.** A Quest-style on-screen keyboard has word suggestions and next-word
  prediction, and keyboard layouts for 11 languages.
- **Comfort first.** Snap or smooth turning, a comfort vignette, a short blink over jumps,
  recentring, and an option to keep your view steady when a script moves the camera.
- **In-world tools.** You get arc teleport, push-to-talk, a camera zoom that follows
  your laser, a chat-only mode and an unread-message indicator.

## Features

### Viewing
- Stereo rendering with per-eye asymmetric projection, straight from the headset's field of
  view.
- First-person view from the avatar's eyes, including while seated. The avatar's own head
  attachments are hidden so they do not block the view.
- Eye height comes from the avatar, or from your own height. Your height can be entered by
  hand or measured with the headset.
- Name tags and floating text are sized for the headset's own field of view.
- An optional lighter-graphics preset for VR (shadows, reflections, depth of field, mirrors
  and draw distance) that takes effect as soon as it is switched. Your saved settings are
  never touched; they come back as soon as the preset or VR is switched off.

### Moving
- **Walking and strafing** with the left stick, and running when the stick is held all the
  way for a moment; a short vibration tells you that you are running. You walk where you
  look, or optionally where your left hand points.
- **Turning** with the right stick, in steps of 15°, 30°, 45° or 90°, or smoothly at an
  adjustable speed.
- **Flying.** Hold the right stick up to take off; push up or down to rise or sink.
- **Arc teleport.** Hold A to aim a falling arc, reaching some 27 metres, and release to go
  there. The arc refuses walls, steep surfaces and places where RLVa does not allow you to go.
- **Recentre.** Hold X to make the way you face now straight ahead.

### Comfort
- A comfort vignette with Off, Low, Medium and High levels. It is triggered by real view
  motion (walking, flying, vehicles, camera moves), not by head movement. It closes as you
  start moving, stays while you move and opens shortly after you stop; rising and sinking
  count less than moving forward.
- A short blink to black over snap turns and teleports. Fast flying and fast camera moves
  are not taken for jumps.
- A script or seat that takes over the camera does not drag your view around. This can be
  switched off.

### Interface
- The full viewer UI on a panel. It can be curved round you where the runtime supports
  cylinder layers (in every mode, the windows shown alone too), and it keeps the size and distance you last gave it. It can optionally
  glide back into view when you turn away, not before you look past its edges.
- A laser pointer on each hand. Trigger and grip act as the left and right mouse buttons,
  double-click works, and the laser colour and opacity can be set.
- Haptic ticks as the laser crosses keys and buttons, and a firmer pulse on press.
- A wrist menu: lift your left controller and look at it for quick buttons (panel, chat, settings, photo,
  recentre, fly / land / stand up). Panel, chat and settings each close again on a second press.
- Your own date and time above the wrist menu's buttons: the date in CosyVR's language, the time as your Windows writes it.
- A chat-only mode that shows just the conversation window where it was on the full panel,
  together with any open script dialogs. Drag a window by its title bar to move it anywhere
  around you. A glowing dot shows unread messages (private chats only by default) and
  offers from people, such as a teleport offer.
- Context and pie menus open where you look; a trigger press beside one closes it. When you
  look away from the panel or at its edge, the panel comes to you so the menu shows whole.
- With the panel hidden or only the chat shown, the windows you open, alerts from the grid
  (a refused teleport, an ejection) and questions from objects (an attach request) still
  come up in front of you, square on to your eyes, and the keyboard works in them. Alerts
  stack just above the window in front of you (with the chat shown, script dialogs too, or
  beside it when there is no room above) and move with it; nothing is cut off at the
  panel's edge, the windows make room instead. The full panel comes up with the
  conversation window straight ahead and those windows beside it; the first time in a VR session the conversation window starts in the panel's middle, and goes back to its desktop place when VR stops. On the full panel too, a window you open over the conversation window (a profile from it, the settings) comes up beside it while it stays where it is. Script dialogs come up only from the object you touched, not from a shop
  greeting you as you arrive.
- A left-handed mode that swaps the controllers.
- Your real controllers in your hands: Meta Quest Touch Plus models, textured, from Meta's
  own controller art (see [Controller models](#controller-models)). Without them, simple
  boxes show where your hands are. They can be hidden, leaving only the lasers.
- VR screenshots of what the right eye sees, with the panel, the keyboard and the wrist menu
  (unless taken with that menu's own photo button), saved as PNG files to `Pictures\CosyVR`.

### On-screen keyboard
- A keyboard on its own layer that can be typed with both hands, with a symbols page,
  emoticons, a repeating backspace, shift and caps lock. It comes up when you press a text
  field, low in front of you and tilted back, so you can type with your arms resting. It always
  comes up below the window you type in, as large, as far away and as low as you last dragged
  it; a window that stands too low for that rises while you type and goes back down after.
  When the panel follows your head, the keyboard comes along under the window, up too when
  you look up, at the same distance below it, and tilted with a window that stands tilted off
  to the side.
- A line above the suggestions shows what you are typing, so you need not look up from the
  keys. Press anywhere in it to put the cursor there; a suggestion you pick replaces the whole
  word the cursor is in. While there is text to paste, a key with a clipboard stands at its end.
  It can be switched off.
- Copy and paste: drag over text with the right trigger to select it, then press the right grip
  on it for the cut, copy and paste menu. The keyboard stays up while you copy from a
  conversation. The clipboard is shared with Windows.
- Writing in several languages: mark the ones you use in the CosyVR settings, and a key on the
  keyboard goes through them. Each conversation opens in the language you last chose in it, or
  in the one it is written in.
- Word completion and next-word prediction, learned locally from what you write in private
  messages and nearby chat (your own lines in the 1:1 IM and nearby chat transcripts, and
  what you type there on the keyboard; groups and other people's lines are left out), over a
  word list for the keyboard's language, as a phone keyboard does: words you have never
  written are suggested and swiped too. Each keyboard language learns and suggests its own
  words. What typing taught is kept between logins as word counts only, never messages, and
  a button in the CosyVR settings forgets it. Word lists for English,
  Turkish, Danish, German, Spanish, French, Italian, Polish, Portuguese and Russian.
- Swipe typing: hold the right trigger on the first letter and glide over the others; the
  word is typed as you let go, with a fading trail in your laser's colour behind the
  pointer. The next likeliest words are offered in its place. Quick presses always type
  their letter, so fast typing with both hands is not taken for a swipe. It can be switched
  off.
- Layouts for English, Turkish, Azerbaijani, Danish, German, Spanish, French, Italian, Polish,
  Portuguese and Russian.

### Languages
- CosyVR Viewer's own menus, settings and messages are available in 13 languages: English, Turkish,
  Azerbaijani, Danish, German, Spanish, French, Italian, Polish, Portuguese, Russian,
  Japanese and Chinese.

## Controls

Meta Touch controllers, right-handed. Left-handed mode mirrors the controllers; the menu
button stays on the left.

| Control | Action |
| --- | --- |
| Right trigger | Left click (UI or world); on the keyboard, hold and glide over the letters to swipe a word |
| Right grip | Right click: context and pie menus, opened where you look |
| Right stick left/right | Turn (snap or smooth) |
| Right stick up/down | Jump or crouch; held up, start flying; rise or sink while flying |
| **A** (hold) | Aim the teleport arc; release to teleport |
| **B** | Push to talk (follows your voice settings: hold or toggle) |
| Left stick | Walk and strafe; hold fully to run |
| Left trigger | Type on the keyboard; elsewhere, hold to zoom the camera to what the laser points at, then use the right stick to zoom and orbit. The camera stays where you leave it; push the left stick to come back to your avatar |
| Left grip (hold) | Grab the panel; the right stick moves it nearer or further and resizes it |
| **X** (hold) | Recentre |
| **Y** | VR screenshot |
| Menu button | Cycle: full panel, chat only, hidden |
| Lift the left controller and look at it | Wrist menu |

To switch VR on or off, use **CosyVR > VR Headset** or **Ctrl+Alt+F7**. All options are in
**CosyVR > CosyVR Settings**.

## Download

Bought CosyVR Viewer? Join the [CosyVR Discord server](https://discord.gg/jeeJfp7Rkk), run
`/verify` in #verify with your Second Life username and order number, then run `/download`
in #downloads for your personal link.

Not yet? Get it on the
[Second Life Marketplace](https://marketplace.secondlife.com/p/CosyVR-Viewer/28988148).

Or build it yourself from source (see [Building](#building)).

## Requirements

- Windows 10 or 11, 64-bit. The viewer runs on your PC and streams to the headset; it does
  not run on a standalone headset by itself, and there is no Mac or Linux version.
- A PC VR headset with an OpenXR runtime that supports OpenGL (`XR_KHR_opengl_enable`),
  for example Virtual Desktop (VDXR), Meta Quest Link or SteamVR.
- Meta Touch-style controllers.
- A capable GPU: Second Life renders every frame twice in VR. Development uses an RTX 3060
  Laptop GPU. AMD and Intel graphics are not tested.

## Controller models

The controller models belong to Meta. The installer includes them, but this repository
does not. If you build the viewer yourself, add them like this to see them in VR:

1. Download **Meta Quest Hardware Art** from
   [Meta's developer site](https://developers.meta.com/vr/downloads/package/oculus-controller-art/)
   and unpack it.
2. Run the converter, which needs only Python 3:
   ```
   python scripts/cosyvr/convert_controller_models.py <unpacked folder>
   ```
   It writes the Touch Plus models into `%APPDATA%\CosyVR_x64\user_settings\vr_controllers`.
   CosyVR Viewer picks them up the next time VR starts.

Meta allows the art to be used to show the matching controller in a VR application. See
the attribution file in the package; the same terms are in the viewer's `licenses.txt`.

## Antivirus

Some antivirus programs check every file the viewer reads and writes. This can slow it
down or block parts of it, such as voice or web pages. If that happens, add CosyVR Viewer
to your antivirus program's exclusions (also called the whitelist):

- Folders: the install folder (`C:\Program Files\CosyVR` by default),
  `%APPDATA%\CosyVR_x64` (settings and logs) and `%LOCALAPPDATA%\CosyVROS_x64` (cache).
- Programs, all in the install folder: `CosyVR.exe`, `SLPlugin.exe`, `SLVoice.exe` and
  `llplugin\dullahan_host.exe`.

**Help > Whitelist adviser** in the viewer shows the exact folders and paths of your own
installation. Each antivirus program adds exclusions in its own way; in Microsoft Defender
it is Windows Security > Virus & threat protection > Manage settings > Exclusions.

## Building

CosyVR Viewer builds exactly like Firestorm. The steps are in [doc/building_windows.md](doc/building_windows.md).
The differences:

- Use the `ReleaseFS_open` configuration.
- Configure with `-DUSE_OPENXR:BOOL=ON`. The OpenXR loader (1.1.40, static) is fetched by
  autobuild.
- An OpenSim build (`-DOPENSIM:BOOL=ON -DHAVOK_TPV:BOOL=OFF`) avoids the private Havok
  package.

```
autobuild configure -c ReleaseFS_open -A64 -- -DOPENSIM:BOOL=ON -DHAVOK_TPV:BOOL=OFF -DUSE_OPENXR:BOOL=ON
autobuild build -c ReleaseFS_open -A64 --no-configure
```

The VR code lives in `indra/newview`:

- `llviewerVR.*`: the VR session, input and UI.
- `llvrbackend*`: OpenXR.
- `llvrkeyboard.*`: the on-screen keyboard.
- `llvrlanguage.*`: languages and the settings window.

## Status

CosyVR Viewer is under active development and tested with Meta Quest 3. Every version is tested in
the headset before the next one builds on it.

| Version | What it added |
| --- | --- |
| 0.6.22 | The keyboard learns and suggests words for each language apart, learns from what you write in nearby chat too, opens in each conversation's language, with a key to change it, and shows what you are typing in a line above the suggestions, where you can place the cursor and paste; a clock on the wrist menu; the search boxes let you delete again; the full panel comes up with the conversation window straight ahead, in its middle the first time in a VR session, and the windows you opened beside it, and the conversation goes back to its place once the notices and windows it made room for close; on the full panel too the settings and the windows you open over the conversation window, such as a profile from it, open beside it, and it stays where it is; the keyboard always comes up below the window you type in, no longer covers its bottom and comes along when the panel follows your head, up too, at the same distance and tilted with the window; a smoother swipe trail; VR screenshots include the wrist menu; Help > Troubleshooting opens the CosyVR Discord server |
| 0.6.21 | Messages that send you to support name the CosyVR Discord server, not Firestorm's support; open drop-down lists in VR no longer show the controls below them; leaving the zoom camera with the left stick no longer moves or turns your avatar, and the right stick turns without ending the zoom; teleport, friendship and item offers light the message dot; the height slider works when seated; [privacy policy](PRIVACY.md) |
| 0.6.20 | The antivirus reminder at first start opens CosyVR's own guide instead of Firestorm's |
| 0.6.19 | The window title and About show CosyVR's own version; the installer brings the VR controller models |
| 0.6.18 | First installer; your own avatar no longer vanishes after a teleport; the settings fit in every language; VR screenshots at the headset's own resolution with sharp panel text; chat mode brings up the private messages; a second window on the hidden panel opens beside the first and moves on its own |
| 0.6.17 | CosyVR's own login page, icon and links, and no data from Firestorm's servers at start or login; the VR keyboard comes up under the window you type in and stays where you move it; no message dot while the chat is in sight |
| 0.6.16 | Windows and dialogs shown with the chat alone or the panel hidden can be clicked right after a teleport; the wrist menu's settings button closes the settings on a second press; the keyboard comes up further right |
| 0.6.15 | Fast flying and fast zoom camera moves no longer black out the view; a right-click on the world brings the panel to where you look so the pie menu is not cut off |
| 0.6.14 | The log tells more about why your own avatar can vanish after a teleport, leaving only its name tag |
| 0.6.13 | New name: CosyVR Viewer. Settings, logs and VR controller models now live in `%APPDATA%\CosyVR_x64` |
| 0.6.12 | Word suggestions learn only from your private messages, remember typing between logins, and can be forgotten from the settings |
| 0.6.11 | Keyboard word lists for 10 languages under what the chat logs teach, your own lines counting most |
| 0.6.10 | Keyboard half a height higher and a little to the right, turned to face you |
| 0.6.9 | Curved panel in every mode, no window cut off at the panel's edge, windows in front stay there when the full panel comes up, notices no longer push the window in front aside, wrist menu needs a lift |
| 0.6.8 | Keyboard lower and a little more tilted, back at the distance you last dropped it; settings from the CosyVR menu also open beside the chat |
| 0.6.7 | Keyboard nearer and more upright, dialogs beside the chat when there is no room above, settings beside the chat on the full panel, the panel follows only once you look past its edge |
| 0.6.6 | Dialogs and alerts stack above the chat window, shop dialogs stay out of the hidden panel, windows on a hidden panel follow you, the keyboard sits higher, a wider default panel distance, swipe typing that leaves quick presses alone |
| 0.6.5 | Alerts and object questions over a hidden panel, menus and dialogs square on to the eyes, keyboard in windows opened over a hidden panel, settings alone from the keyboard too |
| 0.6.4 | Keyboard comes up on text fields again, windows carried round you by their title bar, panel follows sooner, longer teleport, settings alone from the wrist menu |
| 0.6.3 | Swipe typing on the keyboard; pie menu slices take the laser to their edge |
| 0.6.2 | Keyboard only on text fields and at the waist, chat window stays put and moves in space, steadier vignette, menus where you look, longer teleport, clearer running, instant lighter-graphics switch |
| 0.6.1 | Meta Quest Touch Plus controller models, with an option to hide the controllers |
| 0.6.0 | Arc teleport, push-to-talk, recentring, running, haptics, wrist menu, curved panel, left-handed mode, own-height mode, script camera guard, VR text scale, lighter VR graphics, two-column settings |
| 0.5.5 | Smooth turning, comfort vignette, laser colour and opacity |
| 0.5.4 | See-through HUDs; panel, dialogs and keyboard open where you look |
| 0.5.0 – 0.5.3 | CosyVR menu and settings in 13 languages, keyboard layouts, next-word prediction, VR screenshots, script dialogs on a hidden panel |
| 0.4.0 | Quest-style keyboard on its own layer, word suggestions, chat-only mode, message dot |
| 0.3.x | First-person view, movable panel, HUDs, double click, flying, camera zoom, steadier laser |
| 0.2.0 | Touch controllers, laser pointer, UI panel |
| 0.1.0 | Stereo rendering and head tracking over OpenXR |

Planned next: video recording in VR and voice dictation for the keyboard.

## Privacy

The viewer collects nothing for us: no analytics, no crash reports, no update check. See
the [privacy policy](PRIVACY.md) for what it and the purchase check handle.

## Credits and licence

- Based on [Firestorm Viewer](https://github.com/FirestormViewer/phoenix-firestorm), itself
  derived from the [Second Life viewer](https://github.com/secondlife/viewer) by Linden Lab.
- The VR approach follows the [P373R VR Mod](https://github.com/humbletim/p373r-vrmod),
  rewritten for OpenXR.
- Licensed under the GNU Lesser General Public License 2.1, like the viewer it is based on.
  See [LICENSE](LICENSE) and `doc/LICENSE-source.txt`.
- The keyboard's word lists (`indra/newview/app_settings/cosyvr_words`) are cut from Hermit
  Dave's [FrequencyWords](https://github.com/hermitdave/FrequencyWords) 2018 lists, built
  from the OpenSubtitles corpus, under [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/);
  see the README there.

CosyVR Viewer follows Linden Lab's Third Party Viewer Policy. Second Life is a trademark of Linden
Research, Inc. Meta Quest is a trademark of Meta Platforms, Inc. CosyVR Viewer is not affiliated with
either company.
