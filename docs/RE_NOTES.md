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
SF2's device.c parses the embedded text first and then `app.icf` and
`game.icf` from the data folder. Vector has neither file, so everything it
needs is in `vec_game.config`, including the `{...}` condition blocks, which
the parser must evaluate (DispAreaQ, OS=ANDROID).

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

## Boot on the qemu harness (bring-up build, no shims)

`VEC_RUN_ENTRY=1 ./scripts/harness.sh`, every import on a logging stub:

1. `s3eDebugTraceLine` (stub returns 0).
2. `s3eExtGetHash` (stub returns 0 = success, leaving the table NULL).
3. Jump through the NULL table: SIGSEGV at pc 0, **lr 0x4a345cbc**, in
   0x4a345c3c: `s3eExtGetHash(0xcc0b4a28, table, 0x50)` (s3eThread, an
   80-byte table **(as SF2)**). A zero return marks the extension loaded
   and calls a slot; non-zero shows the assert and returns 0. Next step: s3eExtGetHash returning
   S3E_RESULT_ERROR for unknown hashes, and an s3eThread table
   (SF2's thread.c).

## libs3e_android.so

`apk/lib/armeabi-v7a/libs3e_android.so` is 800,160 bytes. SF2's
property-enum findings (s3eSurfaceGetInt, s3eGLGetInt, s3eMemoryGetInt,
s3ePointerGetInt, s3eFileGetFileInt, s3eCompression) came from that SDK's
copy and are a good first guess. Check any that matter against this one with
`./scripts/rea.sh decompile libs3e <function>`.
