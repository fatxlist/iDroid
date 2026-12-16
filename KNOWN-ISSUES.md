# Known issues

Read this before reporting. Please don't open a new issue for what is listed here; if you have
something new about one, add it with your logs to the issue named.

## Open issues

- **iOS shows Wi-Fi off and no cellular service.** iOS reaches the Internet through Android's
  connection whatever these show (tiann/iDroid#96): try a page in Safari. iOS has no cellular
  modem; showing Android's Wi-Fi in iOS is tiann/iDroid#235.
- **No network in some apps, or in all of iOS**: tiann/iDroid#210.
- **Photos draws a photo black at full size** (its thumbnail draws): tiann/iDroid#193.
- **A large Unity game (星布谷地, `PetitPlanet`) opens, shows its notice and logs in, then cannot
  download its data.** Its download is libcurl's `getaddrinfo()`, which tiann/iDroid#210 breaks;
  the game's own `Player.log` says `error=No Internet Connection` for its first API call, and
  the JIGUANG SDK it ships repeats `DNS request failed`. Login itself works because it goes
  through Network.framework. While the game is up its UI runs at about 10 fps (the completion
  wait, tiann/iDroid#671), and `audiomxd` asserts `waveform is not loaded` when the game asks
  for its audio.
- **Android's navigation gestures get in the way of iOS's** swipe up from the bottom and its
  swipes down from the top: tiann/iDroid#87. For the Home Screen, use a Back gesture from the
  right edge of the screen, or the Back button. A swipe an iOS app takes from the right edge
  itself (Safari's forward) does not reach it for that.

## How long it takes

Preparing the firmware takes roughly two minutes after the download, and the first boot reaches
the Home Screen in roughly a minute; later boots take under a minute. A first boot still short
of the Home Screen after several minutes is stuck, not loading: report it with the logs.

## Supported device

Only **Google Pixel 10 (`frankel`)** running Android 17 is supported. The first-run guide's
checks (LSE atomics, kernel PAC prctl, ≥ 6 GB memory, 50 GB free storage) all pass on it.
Other devices are out of scope for this fork; see
[upstream iDroid](https://github.com/tiann/iDroid) for multi-device support.

## GPU

This build targets **Google Pixel 10 (`frankel`)** running Android 17 with the Imagination
**PowerVR DXT-48-1536** GPU (Vulkan 1.4, system driver, [docs/gpu/powervr.md](docs/gpu/powervr.md)).
`shaderOutputViewportIndex` is optional (tiann/iDroid#21) and `BGRA8Unorm` storage goes through
an RGBA8 view (tiann/iDroid#121). A screen opened for the first time can still stall while the
driver compiles its pipelines; the pipeline cache (tiann/iDroid#22) spares the next time.

One PowerVR D-Series limitation is known and accepted (tiann/iDroid#663): a shader that takes a
derivative (or an implicit texture LOD) of a color it fetched from the framebuffer can draw a
wrong pixel along a triangle's edge. Such a device reports
`shaderTileImageReadFromHelperInvocation` false, so the on-chip tile read
(`VK_EXT_shader_tile_image`) returns Vulkan's *poison* in an edge's helper lane, where the
slower sampled path would read the correct texel. A plain `[[color(n)]]` fetch that does not
feed a derivative is unaffected; the fault needs that narrow shader shape and a triangle edge
in the same pixel.

## The signing key

This fork has no official signed builds. Sign your own builds with your own key.

## How to report

Long-press the app's icon → **Settings** → **Share logs**, after the problem and before opening
the app again (each boot overwrites the log), and attach the ZIP file along with your Pixel 10's
Android build number to a [bug report](https://github.com/fatxlist/iDroid-frankel/issues/new).
