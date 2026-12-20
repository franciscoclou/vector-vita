# Reverse-engineering notes

Build: Vector 1.2.0 (`com.nekki.vector`, versionCode 5000101, minSdk 14),
armeabi-v7a. Addresses are **link-time** (image base `0x4A000000`) unless
noted; the loader and the harness log crash addresses in this form.

The Shadow Fight 2 port next door
(`../com.nekki.shadowfight_1.9.38-1000109_minAPI11(armeabi-v7a)(nodpi)_apkmirror.com`,
its `docs/RE_NOTES.md`) was built from the same Marmalade SDK generation.
Anything below marked **(as SF2)** was checked against it; anything that
only says "SF2 had ..." is a lead, not a finding.

## Vector.s3e container

`assets/Vector.s3e`, 1,469,372 bytes,
sha256 `36ee13eb420cfa75c84bc8ff2dc1c2f271916a35d2f158664b1934aa98c10e18`.

| offset | value | meaning |
|---|---|---|
| 0x00 | `5D` | LZMA properties (lc=3, lp=0, pb=2) |
| 0x01 | `00 00 01 00` | dictionary size 0x10000 (64 KiB) |
| 0x05 | `01 09 42 00 00 00 00 00` | uncompressed size 4,327,681 |

No end marker; the last 7 bytes do not decode (as SF2). Feeding the tail
byte by byte (`scripts/make_game_data.py`) yields 4,327,680 bytes: **1**
byte short, inside the XOR'd licence string ("extra" section), which
nothing reads. The output is zero-padded to the declared size.

## XE3U image (decompressed)

`python3 -I scripts/s3e_info.py game_out/Vector.s3e.raw header`:

| field | value |
|---|---|
| magic / version | `XE3U` / 0x42800 **(as SF2)** |
| flags / arch | 0xa / 0x10c |
| fixups | 0x1269 + 0x1714c |
| code (file / mem) | 0x183b5, 0x408398 / 0x41678c |
| data_off (in blob) | 0x3ec000 (text is everything before; page aligned) |
| entry | blob + 0 (`_IwMain` crt0) |
| config | 0x4c + 0x121d: embedded s3e.icf **and** app.icf (below) |
| base | 0x4a000000 **(as SF2)** |
| sig / extra | 0x42074d+0x8c / 0x4207d9+0x128 |

So text is 0x4a000000..0x4a3ec000, data+BSS 0x4a3ec000..0x4a41678c.

Fixup subsections:

- **0** import names: 344 names.
- **1** base relocations: 21,663, all in the data segment (the harness
  log says "0 outside data").
- **4** import slots: 352 (some names have more than one slot). Code
  reaches them through 331 PLT-style veneers at the start of text
  (`s3e_info.py <image> veneers`).

Mapped at 0x98000000 on the qemu harness, the loader applies every
relocation and fills every slot, and the entry point runs (see "Boot" below).

## Embedded config: no app_android.icf

Unlike SF2, the APK has **no** `assets/app_android.icf`. The config
section holds Marmalade's s3e.icf (ends `# -- END S3E.ICF --`) followed by
the app's own settings:

```
[MySettings]  isIphone=0  Version="1.0.3"  ID_APP=554597348
              ANDROID_DEVICE=1  isFree=1
[S3E]         MemSize = 60000000
              { [S3E] DispAreaQ > 921600 }  MemSize = 110000000  {}
              DispFixRot = Landscape   SysGlesVersion = 2   MemNoMsgOnFail = 1
              {OS=ANDROID}{RUNTIME=ART} SysStackSwitch=0 {}
[GL]          EGL_DEPTH_ENCODING_NV = 0x30E3
[s3e]         SysAppVersion=1.1.0  SysAppCaption="Vector"
              AndroidExtSo="libs3eDialog.so;libs3eAndroidGooglePlayBilling.so;
                libs3eAndroidNotifications.so;libs3eAndroidNotificationCB.so;
                libs3eProgressDialog.so;libs3eTapjoy.so;
                libs3eGooglePlayServices.so;libs3eSponsorPay.so"
[TRACE]       DERBH=0 ... (all trace channels off)
```

DispAreaQ is width x height: the Vita's 960x544 = 522,240, so the game
asks for MemSize = 60 MB (src/main.c reserves a 160 MB newlib heap).
Vector has no `app.icf`, so device.c reads everything from
`vec_game.config` and evaluates the `{...}` blocks: `{OS=X}` is true for
ANDROID, `{RUNTIME=X}` for ART, `{ID=ANY}`/`{CLASS=ANY}` always, a
`{ [Sec] key OP N }` test compares a setting (DispAreaQ = 960x544), and
consecutive conditions must all hold until `{}`. The harness logs
"config: 31 entries, MemSize=60000000".

## Imports compared with Shadow Fight 2

`s3e_info.py <image> imports` on both images: Vector has 344 names, SF2 347,
**337 shared**.

Only in Vector (new shims to write):

- `s3eAudioIsPlaying`: MP3 music (`menu.mp3`, `music_pk.mp3`,
  `music_dinamic.mp3`). SF2's sound.c already decodes MP3 with minimp3.
- `s3eVideoGetError`: with s3eVideoPlay/IsPlaying/Stop/Register/UnRegister
  (SF2 imported those too but its stubs were enough). Vector plays
  `Video/intro.mp4` and `Video/end_video.mp4`.
- `s3ePointerGetX`, `s3ePointerGetY`: single-touch polling.
- `s3eSoundGetInt`
- `s3eVibraVibrate`
- `s3eFileDeleteDirectory`

In SF2 but not Vector: `glIsEnabled s3eAudioRegister s3eFileListClose
s3eFileListDirectory s3eFileListNext s3eFileReadString s3eFileRename
s3eKeyboardGetState s3eSoundChannelStop s3eSurfaceSetInt`.

By family: 209 gl*, 19 egl*, s3eFile 17, s3eDevice 11, s3eSocket 10,
s3eSound 9, s3ePointer 7, s3eDebug 7, s3eAudio 7, s3eVideo 6, s3eTimer 6,
s3eSurface 6, s3eAccelerometer 5, s3eKeyboard 4, s3eInet 4, s3eMemory 3,
s3eCompression 3, s3eConfig 2, s3eVibra 1, s3eExt 1, s3eMalloc/Realloc/Free.

Code is ARM, softfp (as SF2): every shim taking or returning a float needs
`SOFTFP` (`__attribute__((pcs("aapcs")))`).

## Extensions (s3eExtGetHash)

Each loader passes `error loading extension: <name>` to
`s3eDebugAssertShow` next to a `movw/movt` hash, as in SF2. Found so far
(`scripts/func_strings.py` + a movw/movt scan):

| extension | hash | where |
|---|---|---|
| s3eThread | `0xcc0b4a28` **(as SF2)** | loader at ~0x4a345ab0, string ref 0x4a345b3c |
| s3eDialog | `0xa6c1a5c0` **(as SF2)** | ~0x4a0015a4 |
| s3eAndroidGooglePlayBilling | `0xe13464e5` | ~0x4a001250 |
| s3eIOSAppStoreBilling | `0x435a572a` | ~0x4a00182c |
| s3eIOSGameCenter | `0x79dc6b96` | ~0x4a001b4c |
| s3eIOSNotifications | `0xda6cd035` | ~0x4a00245c |

Hashes not yet read: s3eAndroidNotifications / NotificationCB (strings
referenced at 0x4a2c9270 / 0x4a2c91b4), s3eSponsorPay (0x4a2c94c8),
s3eTapjoy (0x4a2c9b38), s3eOSExec (0x4a345930), s3eOSReadString
(0x4a345a24).

There is **no** s3eDeviceUniqueID string, so SF2's "empty device ID =
Hack error" anti-tamper probably does not exist here. Unconfirmed.

SF2 needed s3eThread before anything else (its first std::mutex threw
without it): slots 3 Create, 4 GetCurrent, 9 LockCreate, 12 LockAcquire,
13 LockRelease, 14 SemCreate, 16 SemWait, 17 SemPost, with thread handles
as integer IDs from 4000. Same hash, so probably the same table.

## Game files

Marmalade's `rom://` is the APK's `assets/`; `make_game_data.py` copies it
flat into `game_out/` (39 files, 86 MB). Unlike SF2 there is no
`assets/assets/` nesting. Strings in the image name:

- Derbh archives: `GUI_1024_768.dz`, `GUI_2048_1536.dz`, `animations.dz`,
  `common_xml.dz`, `fonts.dz`, `level_xml.dz`, `sound.dz`,
  `track_content_{1024,2048,universal}.dz`, `track_techno_{1024,2048}.dz`
  (the `_1024`/`_2048` pairs are presumably picked by screen size).
- `cache://track_techno_1024.dz`, `cache://track_techno_2048.dz`,
  `cache://ADwin.dz`, `vector/MoreGames/mg.dz`: a `cache://` drive SF2 did
  not use, and possibly downloadable content. Open question.
- `ram://` and `ram://tmp%x`.
- Loose: `Moves_new.xml`, `Fonts/*.ttf|fnt|png`, `Graphics/...`,
  `Video/*.mp4`, `*.mp3`.

## Boot on the qemu harness

### With no shims (bring-up build)

1. `s3eDebugTraceLine` (stub returns 0).
2. `s3eExtGetHash` (stub returns 0 = success, leaving the table NULL).
3. Jump through the NULL table: SIGSEGV at pc 0, **lr 0x4a345cbc**, in
   0x4a345c3c: `s3eExtGetHash(0xcc0b4a28, table, 0x50)` (s3eThread, an
   80-byte table **(as SF2)**). A zero return marks the extension loaded
   and calls a slot; non-zero shows the assert and returns 0.

### With SF2's thread, memory, device, file, compression and GL shims

SF2's s3eThread table works unchanged. The boot order is then:

- `s3eDeviceGetString(36)`, `s3eDeviceGetInt(25)` (both unknown to SF2's
  shim, answered "" and 0).
- `s3eExtGetHash` asks for `0xda6cd035` (s3eIOSNotifications, 48 bytes)
  and `0x31cbd43d` (4 bytes, not yet named), then after GL for
  `0xcb8b9d07` (112 bytes) and `0xd2580eae` (56 bytes). All answered
  "unavailable" without trouble.
- EGL: picks config 3 (RGB565, no depth) and a GLES 2 context, then asks
  eglGetProcAddress for ~50 OES/EXT/KHR extensions.
- `s3eFileAddUserFileSys` (Derbh), then the archives load.
- The loading screen draws correctly (logo, progress bar), fades out,
  and the intro video starts (below).

### Derbh archives are LZMA

Unlike SF2's zlib archives, every Derbh chunk in Vector's `.dz` files goes
through `s3eCompressionDecompInit` as an **LZMA-alone** stream (5 property
bytes, then an 8-byte length), the same format as `Vector.s3e`. compress.c
decodes it with liblzma's `lzma_alone_decoder` (liblzma is in the vitasdk
image). A stream that runs out of input without an end marker is treated
as finished. fonts.dz (12.9 MB) and animations.dz (9.2 MB) cross file.c's
"hold whole" threshold during boot.

### Videos

`Video/intro.mp4` is played by **0x4a0a3ba4** (as `./video/intro.mp4`) and
`Video/end_video.mp4` by **0x4a02f334** (as plain `end_video.mp4`, which is
not at the asset root; video.c also looks in `Video/`):

```
s3eVideoRegister(2, on_stop, ud);
s3eVideoPlay(name, 1, 0, 0, 0, 0);
if (s3eVideoGetError() == 0) return;     /* wait for on_stop */
/* else: schedule the next scene after 0.5 s */
```

So a non-zero `s3eVideoGetError` skips the video cleanly. video.c plays
the file with sceAvPlayer inside s3eVideoPlay (src/platform/vita_video.c)
and then calls the registered callback; the harness has no decoder and
skips. 0x4a0092b8 calls `s3eVideoIsPlaying` and `s3eVideoStop` if it
returns 1. With the stubs (Play "succeeds", nothing ever calls on_stop) the
game stays on a black screen.

### Main menu

After the intro the menu opens a file with an **empty name** (FUN_4a1e6794
via the menu builder, 0x4a07cc60), which resolves to `ram/`. glibc opens a
directory for reading and ftell says -1, so the harness got size -1 and a
wrapped allocation; the Vita's fopen fails. file.c now refuses directories
on both. Then `s3eAudioPlay("menu.mp3", 0)` and
`s3eSocketGetInt(NETWORK_AVAILABLE)`; the menu draws at about frame 540 on
the harness, its "Stars" panel showing a spinner (offline).

### OS id: Android is 18 here

Vector's libs3e_android.so answers `s3eDeviceGetInt(S3E_DEVICE_OS)` with
**0x12 = 18** (its property backend 0x4f380, `case 0: return 0x12`), not
the 19 SF2's newer runtime used. Reporting 19 sent the game down its
"unknown platform" paths: the menu's home label was never made (below) and
the shop loaded no products. device.c answers 18.

### Platform checks

Small predicates the menus branch on (3 Windows, 14 iPhone, 18 Android):

| function | true when |
|---|---|
| 0x4a18dd04 | `s3eDeviceGetInt(25) == 1234567890` (0x499602d2): a test-device magic |
| 0x4a18dc80 | that magic, or OS == 18 (Android) |
| 0x4a18dccc | OS == 14 (iPhone), unless the magic is set |
| 0x4a18dd28 | logs "Yeah, its Windows!" (always), then OS == 3 |
| 0x4a18dbb4 | `s3eDeviceGetString(2)` (device ID) compared with a constant |

The end-video player 0x4a0a3ba4 skips the video when 0x4a18dd04 or
0x4a18dbb4 holds.

**Main menu label.** The menu builder 0x4a079de0 makes its "home" label as
`home_stars` (0x4a18dc80 or 0x4a18dd28) or `home_records` (0x4a18dccc),
then calls `label->vtbl[0x188]` on it unconditionally (0x4a07c348). With
OS 19 neither branch ran and it called through an uninitialised stack slot
(SIGSEGV, lr 0x4a07c34c). A patch at 0x4a07c1a4 worked around it until the
OS id was found to be wrong; with 18 no patch is needed.

## Main menu buttons

MainScene init **0x4a079de0** (vtable slot **0x4a3f5204**, data, so
menu.c wraps it there) builds the menu. Each button is
`CCMenuItemSprite::create(normal, pressed, this, handler, 0)`
(0x4a1de714); vtbl+0x6c is setVisible, +0xa8 addChild, +0x40 setPosition,
+0x38 setScale. Handlers:

| button | image | handler | does |
|---|---|---|---|
| PLAY | mainMenu_play | 0x4a07817c | mode select |
| STORE | mainMenu_shop | 0x4a0785f8 | store |
| STATS | mainMenu_shop | 0x4a076b40 | stats |
| round icon | mainMenu_daytask | 0x4a076c94 | 0.5 s fade into the scene from 0x4a023bf4, the same one the ending video (0x4a02f334) leads to: replays the ending. Enabled when !0x4a18dbb4 |
| settings | mainMenu_settings | 0x4a078a98 | settings |
| GET FREE | mainMenu_get_free | 0x4a076ea0 | GetFree scene (free coins for ads); item kept at this+0x15c |
| MORE GAMES | mainMenu_games | 0x4a076e80 | MoreGames scene (online) |
| connect | mainMenu_connect | 0x4a076d1c | Facebook/Game Center connect; item this+0x144, icon +0x148, label +0x154 |
| Facebook | mainMenu_facebook | 0x4a076e58 | opens http://www.facebook.com/VectorTheGame |
| Twitter | mainMenu_twitter | 0x4a076e6c | opens http://www.twitter.com/VectorTheGame |

The banner is `BannerController` (0x4a00dbf0 builds it from
`banner_1024.png` / `banner_2048.png`, 512x128 in GUI_1024_768.dz, or
`cache://banner.png`); its click (0x4a00e604) opens the Shadow Fight 2
Google Play page (an appsflyer link on some paths).

Links go through **s3eOSExec** (hash 0xc121bcf7, 8-byte table; wrapper
0x4a3458ac calls **slot 0** as Execute(url, exit)).

The scene keeps PLAY, STORE, the round icon, Settings, Facebook and
Twitter (and one more) in a button list at **this+0x130** (std::vector),
which 0x4a076bbc walks to enable or disable them all (vtbl+0x174). An item
in that list must stay alive: dropping Facebook/Twitter from their menu
crashed there on the freed items.

Button images are added to a shared sprite batch, not to the menu item:
leaving an item out of its menu removes its touch area but not its image
(tried for More Games). Hiding the item (setVisible, vtbl+0x6c) hides its
images too. CCNode: children CCArray at **+0xa8** (ccArray at +0x14:
num, max, arr), parent at **+0xac** (setParent 0x4a1bf80c), addChild impl
0x4a1c08ac.

Port changes (patches.c, menu.c, assets.c): FOLLOW US' addChild
(0x4a07be00) is skipped (a label, not kept); after init, Get Free
(+0x15c), More Games (in Get Free's parent menu) and Facebook/Twitter (in
the button list) are hidden, found by their handler addresses; the banner gets a "NOW ON PS
VITA!" overlay and its link, like the social ones, goes to
github.com/franciscoclou (the banner to shadowfight2-vita).

## Boot and load times (Vita, 444 MHz)

Measured with prof.c on the Vita:

- **Fonts.** The game extracts its fonts from fonts.dz into the writable
  drive's `Fonts/` (FreeType reads them as files): MSJhengHeiBold.ttf 14 MB,
  KOZGOPRO-BOLD.otf 3.5 MB, UnDotum.ttf 2 MB, MYRIADARABIC, 1.ttf, Timers.
  The old-version cleanup **0x4a0e1e90** runs `s3eFileDeleteDirectory
  ("./Fonts/")` (at **0x4a0e1edc**) on every Android launch first, so each
  boot unpacked them again: a 13 s frame, 8 s of it LZMA. patches.c drops
  that call. (Its s3eFileDelete calls remove files of older versions.)
- **Archives.** The shop reopens the small archives (track_content_*,
  sound, level_xml) per item; held only after 1 MB through one open, they
  were read as ~1,000 64 KB windows (18 MB). Every archive is now held whole
  at its first open and shared for the session (~34 MB for the 1024 set).
- **Shop.** "Start Shop Load", then a 16 s frame: 2.6 s of fread, all of
  it `Play-Bold.ttf` (984 reads of 16 KB, ~92 x the 170 KB file); the
  rest is game CPU. The cause is the label renderer's font cache (next
  section).
- The game uses the 1024 asset set: 0x4a009e3c picks 2048 only when
  width x height > 921600.0 (1280x720); 960x544 is 522,240.

First boot measured on the Vita with vita-agent-use (2026-12-01, build of
Nov 8): vitaGL splash ~5 s, Nekki logo 8-12 s, loading screen 15 s, main
menu usable at ~22 s, then 60 fps at ~6% CPU0. Where the time went:

- **0-2.3 s** mapping the image; **2.3-5.3 s** inside vec_plat_gl_init
  (CPU0 100%; vitaGL takes all free main memory above its 16 MB threshold,
  ~175 MB, as its RAM pool). vita.c now logs each step's time.
- **8.8 s**, a 2.9 s frame: fopen 1.2 s, fread 1.0 s. ~300 opens, nearly all
  Derbh member opens (343 of 371 on the harness), ~6 ms each: see
  "Derbh lookup".
- **9.6-14.5 s**, a 5.7 s frame at 0 fps: LZMA 4.1 s, 11.3 MB of
  animations.dz in 11,400 reads. liblzma decodes 2.7 MB/s here (22.7 MB/s
  on the PC, so it is the CPU, not the build). compress.c now caches each
  decoded stream in `port_cache/lzma.pack` (+ `lzma.idx`), keyed by
  CRC-32 + Adler-32 + lengths of the whole input: 252 streams, 11.3 MB for
  a boot to the menu. On the harness the second boot's decomp went from
  1720 ms to 6 ms with identical frames.
- **18 s** the intro video failed (see Videos), **20.5 s** a 3.5 s frame
  building the menu.

After the fixes (same day, second boot so the LZMA cache is warm, intro
skipped): vglInit 1.1 s (vitaGL's RAM pool capped at 48 MB; it mapped
~175 MB before, 2.8 s), the animations frame 3.7 s (decomp 21 ms), menu at
16 s. The fopen time that is left (~2 s) is reading the archives whole
from the card at ~12 MB/s, not Derbh's lookup. Gameplay (Story 1-1):
60 fps at ~10% CPU0; its first load is a 9 s frame (2 s of it LZMA, cached
from then on); swipes and the D-pad both work.

### Menu screens and level loads (2026-12-01)

Found with the `calltime` build (per-frame time of every s3e shim) on the
Vita, warm LZMA cache. Before -> after:

| screen | before | after |
|---|---|---|
| Store -> Tricks | 7.7-7.9 s | 1.2 s |
| Credits button | 11.2 s | 0.7 s |
| Downtown level list | 2.0 s | 0.5 s |
| Select Location | 0.7 s | 0.2 s |
| Story 1-1 load | ~9 s (7.4 s with the stat cache) | 6.0 s |

- **Labels check the font file each time.** Before drawing each label the
  game calls `s3eFileGetFileInt("Fonts/Play-Bold.ttf", 1)` (is a file)
  and `(…, 5)` (modified time): 4521 of each for the Tricks list, 14,882
  calls for the credits. The name has no drive, so each call was a stat
  of `ram/Fonts/...` (missing) and one of the data dir's copy, ~0.7 ms
  each on the memory card: 6.5 s of the Tricks frame. file.c now caches
  stats.
- **Level loads check ~630 names** with s3eFileCheckExists (`v_bg.png`,
  `./Textures/v_bg.png`, `trick_activate.wav`…), nearly all archive
  members that are not on the disk; about 70% are repeats. A full
  s3eFileOpen per check also fell back to an fopen on the card when
  Derbh said no. A Derbh open/close on its own costs ~30 µs (700 calls,
  20 ms). file.c answers disk misses from cached directory listings and
  asks the user filesystems directly.
- **The game writes ~15 files during a level load.** Dropping the whole
  stat cache on each made the next stats queue behind the writer thread
  (15 stats, 550 ms, up to 87 ms each).
- **LZMA cache costs at a level load:** 173 streams. Their 256 KB key
  windows total 40 MB (63 MB at boot), already in memory (100 ms).
  CRC-32 + Adler-32 over them took 600 ms; the lzma3 key hash takes
  235 ms. The hits, 9.7 MB, are read from `lzma3.pack` at ~11 MB/s
  (1.2 s). Reading them through a 1 MB read-ahead window was no faster
  (1 MB sequential reads also ran at ~11 MB/s), nor was a pack rewritten
  in one go, so that is the card's speed, not fragmentation. Decoding
  them cold takes ~2.1 s.
- **Logging stalled the game thread.** A log line written in the caller
  (file, two UDP sends, sceClibPrintf) took ~8 ms, and 460 ms during a
  level load. log.c now writes from a thread.
- What is left of the Story 1-1 load (6.0 s): ~1.6 s in Derbh reads
  (mostly the LZMA cache hits), malloc/free ~0.5 s (~200,000 calls each),
  s3eAudioPlay 0.2 s, textures 0.13 s, and ~3.5 s of the game's own code.

## Derbh lookup

The user filesystem open 0x4a320a54 calls **FUN_4a3208ac(archive, name,
mode)** for each mounted archive, newest first. Mode must be "r" or "rb";
'/' becomes '\\', the part after the last '\\' is the member name, the rest
the directory (none when there is no '\\', or when it is empty and
archive+0x80 is 0). It then strcasecmp()s (0x4a35fff4, folds A-Z only) the
name against every member: archive+0x78 names (NUL-separated, +0x6c u16
count), and for a match asks **0x4a320804(archive, index, dir)**, which
reads the member's list in archive+0x8c (s16 lists ended by -1; the first
entry is 0 for no directory or 1 + an index into the names at +0x7c). The
handle is 0x24 bytes from 0x4a31ff18: [3] = member list + 1 entry, [8] =
archive, [0],[1],[2],[4],[5] = 0, byte +0x1c = 0, linked at the tail of
archive+0x98 (head) / +0x94 (tail) through [2]. derbh.c replaces it (jump
at its entry) with the same logic over a hash index per archive. Boot
mounts 8 archives with 24-271 members.

## Label rendering (cocos2d-x Marmalade CCImage / BitmapDC)

`CCLabelTTF` text is rasterised by FreeType (statically linked) in
cocos2d-x's Marmalade `BitmapDC`. Addresses for 1.2.0:

| address | function |
|---|---|
| 0x4a1e9fac | `BitmapDC::getBitmap(text, w, h, align, fontName, fontSize)` |
| 0x4a1e76b4 | `BitmapDC::openFont(fontPath, fontSize)` |
| 0x4a1e7440 | basename(path) into a std::string |
| 0x4a1f8be4 | `FT_New_Face` (only caller: openFont) |
| 0x4a1f8c1c | `FT_New_Memory_Face`-style open (args struct, FT_Open_Face) |
| 0x4a1f83bc | `FT_Open_Face` |
| 0x4a1f978c | `FT_Stream_Open` (fopen "rb", fseek/ftell) |
| 0x4a1f3028 | `FT_Select_Charmap` (called with 'unic') |
| 0x4a1f2f54 | `FT_Set_Pixel_Sizes` |

BitmapDC fields: +0x0c FT_Library, +0x10 FT_Face, +0x14..+0x1c
m_fontName (std::string begin/end/cap, the basename), +0x20 m_fontSize.

getBitmap: if face, name and size all match it renders at once; otherwise
openFont, then always FT_Select_Charmap + FT_Set_Pixel_Sizes(size). If
openFont fails it retries `fonts/<name>`, then `fonts/Arial.ttf`.
openFont calls FT_New_Face (and FT_Done_Face on the old face) when the
basename **or the size** differs, so screens that mix label sizes reload
the font file for every label. patches.c makes openFont keep the face when
the name matches and only store the new size at +0x20 (0x4a1e7814..1c),
so getBitmap's FT_Set_Pixel_Sizes resizes the kept face. file.c also
holds fonts up to 4 MB in memory, since FreeType seeks to each glyph.

The fonts are referenced as `./Fonts/Play-Bold.ttf` (string 0x4a37091c,
~15 sites) and `fonts/Arial.ttf` (0x4a376fa0, the fallback).

## Videos

`Video/intro.mp4` is **MPEG-4 Part 2** Simple Profile 1280x720 (AAC 48k),
which the Vita's decoder does not play (sceAvPlayer stops at once, no
frame). `Video/end_video.mp4` is H.264 High 1280x720. make_game_data.py
re-encodes both to H.264 Main 960x540 with ffmpeg when it is installed.

Even re-encoded (H.264 Main L3.1 960x540 25 fps, AAC LC 48 kHz,
faststart, same size on the Vita) the player still stopped at once
(event 1 = STOP, never READY, 0 frames), with the frame memory from a
CDRAM memblock, vitaGL's vglMemalign or a CDRAM pool reserved before
vglInit, with or without the path's case fixed. The likely common cause:
`vglInitExtended` calls `vglInitWithCustomThreshold` with a **phycont
threshold of 0**, and without `PHYCONT_ON_DEMAND` (not set in our build)
`vgl_mem_init` allocates every free byte of phycont (~26 MB at boot) as
its own pool. The hardware AVC/AAC decoders sceAvPlayer starts allocate
their working memory as phycont memblocks, outside the memory callbacks.
vita.c now leaves 16 MB of phycont free (vitaGL at the pinned commit:
source/vgl.c `vglInitWithCustomThreshold`, source/utils/mem_utils.c
`vgl_mem_init`). Confirmed on the Vita (2026-12-01): the player now
starts, and its first allocateTexture takes 3.8 MB. Its second asks for
**14 MiB** (with numOutputVideoFrameBuffers = 5), which the 16 MB pool
could not hold, so still no frame. Now 3 output frames and a 24 MB pool.
With the 24 MB pool the request fit, and the player printed (TTY, seen
with vita-agent-use) "Vdec Codec Engine cannot be Opened, 0x80020001
[0x61300000 0xe00000]": the **codec engine cannot use CDRAM**. Each
allocateTexture request now gets a phycont memblock of its own (2295 KB,
14336 KB and 1024 KB for intro.mp4, 960x540), mapped for the GPU, and
vitaGL leaves all of phycont but 1 MB. **intro.mp4 plays on the Vita**:
2151 frames in 86 s (25 fps), then the stop callback and the menu.
Cross/touch skips it.

The end video is played by **FUN_4a02f334** as
`s3eVideoPlay("end_video.mp4", 1, 0, 0, 0, 0)` after registering a stop
callback (S3E_VIDEO_STOP = 2) with the scene as user data; the intro by
**FUN_4a0a3ba4** as `"./video/intro.mp4"`. video.c finds both under
`Video/`. (`./end_video.mp4` and `cache://end_video.mp4` are only the
old-version cleanup 0x4a0e1e90 deleting leftovers.) Tested on the Vita
(2026-12-01) with a test build that served end_video.mp4 for the intro:
450 frames in 17.9 s (25 fps, sound), "finished", stop callback, menu.

## Derbh decompression

Derbh's read 0x4a32178c asks s3eCompressionDecompRead for
min(buffer +0x18, remaining +0x1c) bytes per call; Init at 0x4a321968,
Final 0x4a321690. On the harness one loading frame made ~11,400 calls.

## Deluxe (free vs paid)

FUN_4a00ad9c (app object constructor) reads `[MySettings] isFree` and
stores `isFree == 1` at **app+0x48** (app = `thunk_FUN_4a102ee8()`). It
picks the free or paid shop list and gates the paid content. device.c adds
`isFree = 0` after the embedded config, so the game is the deluxe edition.

## Shop and billing

- Store singleton **FUN_4a0d0f38**, constructed by **0x4a0d0dec**. It loads
  `shop_ids_andr_free.xml` / `shop_ids_andr_paid.xml` (by app+0x48) into
  store+4 on OS 18 / Windows; iOS gets `shop_ids_iphone*.xml`.
- store[8] = iOS App Store ready (FUN_4a001734), **store[9] = Google Play
  ready**: set when s3eAndroidGooglePlayBilling loads (0x4a001158), after
  Start(public key) and Register(2 restore 0x4a0d18dc, 0 purchase
  **0x4a0d162c**, 3 consume 0x4a0cf50c).
- Buy dispatch 0x4a0d3530: store[8] -> 0x4a0d2eb8 (iOS), store[9] ->
  0x4a0d04e0 (Android), else nothing (the dead coin buttons). The coin
  dialog handler is 0x4a010c28 (button tag - 1000 = pack).
- Billing wrappers (hash 0xe13464e5, 10 slots): 0x4a0011c4 Register (slot
  0), 0x4a001280 Start (2), 0x4a001324 RequestPurchase(id, 1, payload)
  (5), 0x4a0013d8 (8), 0x4a001474 ConsumeItem(token) (9).
- Purchase callback 0x4a0d162c(`{error, status, purchase*}`): status 0
  grants via **0x4a0cf6b0(store, id)** (value 100 in the product list =
  full unlock through app vtbl+0x18, else store listener +0x18 gets the
  amount), then consumes when purchase+0x20 (payload) matches. Purchase
  layout as Marmalade's: product id +0x08, time +0x10 (int64), token +0x1c,
  payload +0x20.
- billing.c provides the extension and answers every purchase with
  success on the next yield.

## Controls

The game has keyboard/gamepad controls (it shipped on GameStick/OUYA).
The s3eKeyboard event callback 0x4a1e1768 passes keys to cocos2d's keypad
dispatcher 0x4a1cc58c (0x7f/0x7e become menu/back), which calls each
delegate's vtbl+0xc with the key. Delegates: dispatcher+0x14 (CCArray)
-> +0x14 (ccArray num/max/arr) -> handler+0x14.

- Gameplay: `Scene` keyClicked 0x4a148160 (thunk 0x4a1486ec) and
  `SceneMobile` 0x4a0ae32c (thunk 0x4a0ae78c) turn s3eKey Left 9, Up 10,
  Right 11, Down 12 into the player events "Left"/"Up"/"Right"/"Down" (as
  swipes), unless paused.
- Menus derive `GamepadDelegate` (Credits, SelectModeScene, Shop,
  ShopBasket, TrackScene, Select_trackScene): TrackScene 0x4a0d4dd0 maps
  keys to Android key codes (DPAD 0x13-0x16, BUTTON_A 0x60) for its
  vtbl+0x1c8 (0x4a0d5380: A/B press its buttons).
- Gameplay key handlers also take R 0x28 (restart), P 0x26 (pause), Z
  0x30, and gamepad A/B/X 0x60/0x61/99 gated by `FUN_4a102ee8()`->vtbl+0x68
  (the gamepad mode, off on touch builds).
- **Pause.** While a run is paused the gameplay layer leaves the keypad
  dispatcher; its only delegate is the pause layer (SceneMobile+0x1a8,
  keypad base +0xec), whose CCKeypadDelegate vtable is **0x4a3f6c5c**
  (keyClicked 0x4a09ce44: keys 4/8 activate, 9-12 move a selection via
  vtbl+0x1c4). SceneMobile+0x1a8 is set even when the pause layer is
  hidden, and its isVisible said 0 while paused, so neither tells pause.
  Pause is disabled (HUD icon greyed) during tutorial prompts and while
  the runner falls or dies.
- **Quit confirm.** The pause menu's menu button (80,490) opens "QUIT /
  Back to menu?", a message box whose keypad vtable is **0x4a3f59a8**
  (keyClicked thunk 0x4a07fc38 -> 0x4a07fa84, same key scheme). The class
  has several constructors (0x4a080150, 0x4a081000, 0x4a081180,
  0x4a081304), so other message boxes share it. Ok at (363,387), Cancel at
  (597,387); Cancel returns to the pause menu, Ok to the level select.
- The main menu's keypad delegate is another class (vtable 0x4a3f6ec4,
  keyClicked 0x4a0a2ec8).
- Run screen spots (960x544): HUD restart (760,45), pause (853,45); pause
  menu: menu (80,490), restart (797,490), resume (878,490).
- input.c (`run_state`) looks at the delegates on each new button press:
  a gameplay keyClicked = in a run (arrow keys, taps on the HUD), the
  pause vtable = paused (taps on the pause menu), the message box right
  after the pause menu = quit confirm. Anywhere else = the menus
  (menupad.c, below).

### Menus with the gamepad (menupad.c)

Each keypad class has a CCKeypadDelegate sub-vtable [keyBackClicked,
keyMenuClicked, gamepad handler, keyClicked]; every thunk subtracts 0xec
(the object). The dispatcher gives each key to *every* delegate. The
keyboard callback turns s3e key 0x7e into keyBackClicked (Android Back)
and 0x7f into keyMenuClicked; releases are ignored. Most keyClicked map
arrows 9-12 to D-pad codes 0x15/0x13/0x16/0x14, Space 8 / Enter 4 / 0x47
to A 0x60, and "1" 0xe / "2" 0xf to B 0x61, X 99 or Y 100 depending on
the class, for the class's gamepad handler (vtbl+0x1c4..0x1cc).

Settings singleton `0x4a102ee8()` (vtable 0x4a3f2dc8, "MySettings"):
+0x44 platform id, 0 phone here (vtbl+0x44 phone, +0x48 ==1 GameStick,
+0x4c ==2 OUYA, +0x50 console, +0x54 ==3 Samsung, +0x58 ==4 Win32, +0x5c
==5 Win32 demo; the config's `ANDROID_DEVICE` comment lists them, the code
never reads it); +0x1e gamepad mode (get vtbl+0x68 0x4a009bdc, set
vtbl+0x6c 0x4a009dd4, which also tells `0x4a0471f8()`->vtbl+4). Both are
used in dozens of places (store, saves, Win32 paths), so the port sets
neither; menupad.c sets +0x1e only around one key where needed.

| class (keypad vtable) | handler | what it does |
|---|---|---|
| MainScene 0x4a3f52c4 | 0x4a078f4c | Up/Down move +0x1d8 through the list +0x130 (wraps), A activates; init sets +0x1d8 only on GameStick/OUYA/Win32 |
| OptionDialog 0x4a3f69f4 | 0x4a09c898 | Up/Down pick music/sound (label +0x13c/+0x138 coloured), Left/Right ±10, A cycles language 0x4a09c718, B closes 0x4a094ac0; the port walks four rows instead (below) |
| SelectModeScene 0x4a3f8150 | 0x4a0b971c | Left Classic / Right Hunter (sets mode +0xcc of 0x4a056e5c()), A +0x134 (locks respected) |
| LocationScroller 0x4a3f4e28 | 0x4a06c7c8 | Left/Right press its arrows +0x144/+0x140 |
| TrackScene 0x4a3f8d8c | 0x4a0d5380 | A +0x134 (Continue), B +0x130 |
| Select_trackScene 0x4a3f8b28 | 0x4a0ddf6c | Left 0x4a052a54 / Right 0x4a0520f8 scroll the level strip, A plays 0x4a0ddd3c; STORY/BONUS tabs at (124,54)/(296,54) |
| TricksWindow 0x4a3f94a0 | 0x4a0e333c | pre-level: A plays (while +0x1b8 byte 0), Up moves to the tricks row |
| Shop 0x4a3f863c | 0x4a0c399c | departments as one list (Right/Down next, Left/Up previous), selection [0x57] set but not shown |
| ShopBasket 0x4a3f83dc | 0x4a0c0a18 | Left/Right scroll, A Buy +0x134, 99 equip 0x4a0533e8 (gamepad mode only) |
| EndGameScene 0x4a3f36d4 | 0x4a029500 | A next 0x4a028ef8, B level list, 99 (key 0x28) restart |
| Credits 0x4a3f3460 | 0x4a0232cc | Up/Down scroll speed |
| ProfileTab 0x4a3f757c | 0x4a0a53d0 | Up/Down scroll +0x140, **unset on the phone build: crashes** |
| ModalDialog 0x4a3f5bd0, DialogEndGame 0x4a3f59a8, GetFreeDialog 0x4a3f5780, PopupBoostDialog 0x4a3f5558, ShopModalDialog 0x4a3f88e0 | 0x4a07f6dc etc. | two buttons + selection in words that differ per class and hold other things (callbacks) on the phone build: **not used**; menupad.c presses the leftmost visible CCMenuItem under the dialog |
| BuyCoinsDialog 0x4a3f31fc | - | keyClicked no-op; the port moves a selection over its own buttons (below) |
| ADDialog, GetFreeScene, MoreGamesVector, NewGameDialog, Profile | - | back only (keyClicked no-op) |

CCMenuItem: selected +0x160, unselected +0x164, activate +0x15c, the
selected flag byte +0xe4 (CCMenuItemSprite::selected 0x4a1dcdb8).
MainScene's keyBackClicked 0x4a077514 asks "msg_quit" through s3eDialog,
which the port lacks: nothing happens.

**The gadget**: SceneMobile's keyClicked takes 0x60 (also 0x30, and Enter
in gamepad mode) and calls 0x4a0add38 (`GADGET_FORCEBLASTER`, the HUD
button's selector too, registered by 0x4a0ad4bc) when `[0x6b]+0x128` is
set; greyed out in the Story 1-1 tutorial. A level's fail screen is the
pause layer (logs "pauseButton").

### Options rows and the coin packs with the gamepad (menupad.c)

- **OptionDialog** fields: row labels music +0x138, sound +0x13c,
  language +0x140, graphics +0x148 (colour b4d9f0); value labels
  language +0x144, graphics +0x14c (white); sliders +0x1a8/+0x1ac;
  +0x240 byte = the game's handler moves the sound slider (else music),
  its Up/Down toggle it and colour the two labels ffff00 / ffffff
  (0x4a371288). Language index +0x1b8, 0..26; **0x4a09c718** (the
  button's selector) adds one, wrapping 26 -> 0, saves, relabels the
  dialog (0x4a09b830) and sets the value label's font. Graphics:
  **0x4a096760** steps settings vtbl+0x28 2 -> 1 -> 0 -> 2 through vtbl+0x10
  (0x4a009cb8: settings+0x14, written to the settings file at once) and
  relabels (0x4a096180: options_graf_high/normal/low). Content scale =
  settings vtbl+8 (0x4a009b14, settings+0x24); the content layer's scale =
  min(s * h / 1536, w * s / 2048). The port walks Music, Sound, Language,
  Graphics with Up/Down (yellow = selected), Left/Right move a slider or
  step a value back/forth, Cross steps a value forward.
- **BuyCoinsDialog** (typeinfo 0x4a3f3220, vtables 0x4a3f2fe8 primary,
  0x4a3f31fc keypad): four `moneyButton` packs, GET FREE (tag 1006, the
  GetFree scene) and the back button, all CCMenuItemSprite with the
  dialog as target (CCMenuItem +0xe8 m_pListener); the handler 0x4a010c28
  takes the pack from the tag - 1000 and ignores taps while +0x14c (a
  purchase) is set. The top bar's "+" lives in the dialog's tree but its
  target is the bar. It opens from the "+" and from Store -> Coins.

### Pause menu and tutorial prompts (controls.c)

- `PauseLayer` (primary vtable 0x4a3f6a48, typeinfo 0x4a3f6c84; also the
  fail screen) is built by init **0x4a0a012c** (slot 0x4a3f6ba4) on the
  first pause of a level, at 0,0 with scale 1. Buttons (y 490): menu
  `exitPauseButton` 80, sound/music toggles, `reloadButton` 797,
  `playButton` 878. The port adds a glyph above menu/restart/play.
- PauseLayer destructors: slot 1 0x4a09ce4c, slot 2 (deleting)
  0x4a09d328 (vtable 0x4a3f6a48); it lives until the level is left and is
  rebuilt by init on the next level's first pause. Its dim layer is
  `CCLayerColor::create(ccColor4B)` **0x4a1d7434** (0,0,0,0xc9), scale 5,
  z -2. `CCLayer::create()` is **0x4a1d7330**. The run does not load the
  back button's frames: settings vtbl+4 gives the art's suffix (std::string
  out, this), and `CCSpriteFrameCache::sharedSpriteFrameCache()`
  0x4a2b6ed8 / `addSpriteFramesWithFile(plist)` 0x4a2b9438 load
  `common_content1<suffix>.plist` (the frames were already cached on the
  Vita: the menus leave them in).
- The port's Controls toggle sits at (290,490), between the menu button
  and the sound toggle; the page goes in its own CCLayer (scale as the
  Options dialog's content, 0.708 at content scale 2) over a CCLayerColor
  (0,0,0,0xf8) at z 50/51 of the pause layer.
- Tutorial prompts: SceneMobile virtual **0x4a0ae794** (slot 0x4a3f7c58)
  builds a node +0x148 holding the label +0x14c (`help_*_txt` + `help_*1`
  from `localization_all.xml` in common_xml.dz; console variants
  `help_*_constxt` "Move the Analog stick ...", unused here) and a sliding
  hand +0x150/+0x154. Direction = `**(int **)(event + 0x1ac)`: 0 up,
  1 down, 2 left, 3 right. The port puts the matching button glyph left
  of the label, as its child.
- CCNode vtable: getContentSize +0x68 (const CCSize &), between
  setContentSize and setVisible.
- `.dz` (DTRZ): "DTRZ", u16 files, u16 dirs (the first, empty, not
  stored), u8 version, NUL-separated file names, then per file u16 dir +
  u16 chunks + 0xffff; then u16 archive files, u16 chunks, and per chunk
  u32 offset, u32 len, u32 len, u16 flags (0x200 LZMA-alone), u16 file.
  The LZMA streams carry trailing bytes: decode until the declared size.

## Options dialog

`OptionDialog` (vtable 0x4a3f67e0; slot 1 0x4a095cf0 destructor, slot 2
0x4a095d98 deleting destructor; init 0x4a0967fc at slot 0x4a3f693c).
Fields: +0x118 content layer, +0x12c/+0x130 design size (float 960x544),
+0x134 title label, +0x194 content scale (float; labels are scaled by
1/scale), +0x198 std::string sprite-frame suffix ("backButton" + suffix +
".png"). Rows are CCLabelTTF size 70 (titles 100) in the localization's
font (0x4a06c290 -> 0x4a068d30 returns its name as a std::string), row
labels coloured (0xb4,0xd9,0xf0). cocos2d-x 2.x entry points used:
CCLabelTTF::create 0x4a1d57c8, CCSprite::create 0x4a2b4adc,
createWithSpriteFrameName 0x4a2b4c5c, CCMenuItemSprite::create 0x4a1de714,
CCMenu::create 0x4a1db7e0 (CCMenu vtable 0x4a4015d8, CCSpriteBatchNode
0x4a403650), operator delete 0x4a34282c. CCNode vtable offsets: setScaleX
0x28, setScale 0x38, setPosition 0x40, setAnchorPoint 0x58, setVisible
0x6c, isVisible 0x70, addChild(child, z) 0xa8, CCLabelTTF setColor 0x188;
fields: children 0xa8, position 0x2c, scaleX 0x20.
controls.c wraps init and both destructors to add the Controls page.

## libs3e_android.so

`apk/lib/armeabi-v7a/libs3e_android.so` is 800,160 bytes. SF2's
property-enum findings (s3eSurfaceGetInt, s3eGLGetInt, s3eMemoryGetInt,
s3ePointerGetInt, s3eFileGetFileInt, s3eCompression) came from that SDK's
copy and are a good first guess. Check any that matter against this one with
`./scripts/rea.sh decompile libs3e <function>`.

## Suspend and resume

- The game's main loop (cocos2d-x CCApplication::Run, **0x4a1e10c0**,
  the only caller of s3eDeviceYield) registers S3E_DEVICE_PAUSE (0) ->
  0x4a1e0f48 and S3E_DEVICE_UNPAUSE (1) -> 0x4a1e0f6c, which call
  AppDelegate (vtable 0x4a3f2d78) vtbl+0xc **applicationDidEnterBackground
  0x4a0092b8** and vtbl+0x10 **applicationWillEnterForeground 0x4a009000**.
- Background: in a run (not already paused) presses the run's pause
  button; stops a playing video; logs ">>> application go Pause";
  schedules the push_2hours/4hours/2days/7days local notifications
  through the Android wrapper (vtable 0x4a3f99a8; the s3eAndroidNotifications
  extension, hash 0x8563448b, is unavailable: one s3eDebugAssertShow and
  the calls are skipped); stores s3eAudioIsPlaying() == 1 at app+0x18
  and pauses the music. Foreground: cancels the notifications, clears
  the flag 0x4a122354()+0xf3, resumes the music if app+0x18.
- The Vita gives no warning before a suspension. The port counts resumes
  from a power callback (vita.c) and sends PAUSE then UNPAUSE on the main
  loop's next yield. Seen on the Vita (3.65): back from LiveArea arg
  0x200000 (APP_RESUME), back from sleep 0xa00000 (APP_RESUME |
  APP_RESUMING). sceKernelGetProcessTimeWide does not advance while
  suspended, so the game sees no time jump.
