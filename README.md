# BA2 Limit Fix - Starfield

`BA2LimitSF` is an SFSE plugin that extends the logical BA2 archive indices used
by Starfield's affected ordinary (`GNRL`) and streamed-texture (`DX10`)
registries from the native 8-bit range to a 16-bit range. Each registry can
address logical indices `0..65534`; `0xFFFF` remains reserved as the engine
sentinel. The resulting **65,535 addressable slots per registry** are a
theoretical index-space ceiling, not a claim that 65,535 archives have been
live-tested or that no other engine limits apply.

This build supports **Starfield 1.16.236.0 and 1.16.244.0**. It selects a
separate 29-site manifest for each runtime and refuses every other version.
All original bytes are validated before game code changes; the hooks are
committed as one transaction and rolled back if a write fails.

## Design

- `GNRL`: stable sidecar pages extend the synchronous stream, asynchronous
  stream, archive-name, and full entry-index state.
- `DX10`: sidecars extend archive-name and per-archive metadata state; the two
  texture-load consumers resolve the full index through the entry ResourceID.
- No native slot is sacrificed and no unused-looking header or DX10 chunk
  padding is used to carry index bits.

The manifest contains 18 ordinary Archive2 hooks, 9 texture-registry hooks,
and 2 texture-load consumer hooks. See
[STARFIELD_BA2_LIMIT_RESEARCH.md](STARFIELD_BA2_LIMIT_RESEARCH.md) for the
reverse-engineering evidence and patch design.

## Build and test

Requirements: Visual Studio 2022, CMake 3.23+, Git, PowerShell 7, and vcpkg.
The repository pins the tested CommonLibSF and commonlib-shared revisions and
contains the small CMake/runtime patches required by this project. Prepare that
dependency once before configuring:

```powershell
& '.\tools\Prepare-CommonLibSF.ps1'
$env:VCPKG_ROOT = 'C:\path\to\vcpkg'
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DBUILD_TESTING=ON `
  -DCommonLibSFPath="$PWD\external\CommonLibSF"
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
python tools\verify_starfield.py "C:\path\to\Starfield.exe"
```

The post-build step places the plugin in `package\SFSE\Plugins`. Distribution
archives also begin at `SFSE\Plugins`; they do not embed a `Data` directory.
The normal Release package omits the optional diagnostic INI. The separately
labeled Tester package includes it with successful-path diagnostics enabled and
both fixture-specific probes disabled.

## Install

Install the matching SFSE build for Starfield 1.16.236.0 or 1.16.244.0, then copy
`BA2LimitSF.dll` to:

```text
<Starfield>\Data\SFSE\Plugins\BA2LimitSF.dll
```

Launch through `sfse_loader.exe`. Check the SFSE plugin log if loading fails;
an unsupported runtime or byte mismatch causes a clean refusal with no partial
patch set left installed.

### Starfield Engine Fixes compatibility

Starfield Engine Fixes (SEF) is compatible. If its optional legacy BA2 Counter
is enabled with:

```ini
bBA2Counter=1
bBA2CountLog=1
iBA2CountWarningThreshold=250
```

SEF can display its legacy BA2-limit dialog at the original boundary before
this plugin can continue loading extended slots. Keep SEF installed, but
restore `bBA2Counter` to `0` in its INI (preferably its Custom INI, under the
same section as the original setting):

```ini
bBA2Counter=0
```

`bBA2CountLog` and `iBA2CountWarningThreshold` are then inactive and may be left
unchanged. Do not rely on merely raising the warning threshold when testing
extended slots. BA2LimitSF reports GNRL and DX10 registry totals in its own log.

## Live diagnostic mode

Successful-path diagnostics are disabled by default; detected failures are
always written to the normal plugin log. No INI is needed for normal play. For
a boundary test, create
`BA2LimitSF.ini` beside the DLL:

```ini
[Diagnostics]
Enabled=1
ProbeGeneral=1
ProbeTexture=1
```

`ProbeGeneral` is separately opt-in and requires diagnostics to be enabled. It
schedules a synchronous request for `ba2limitsf/f258.txt` after the boundary
fixture's final GNRL registration (`kPostDataLoad` remains a one-shot fallback),
verifies the exact 37-byte `G258.ba2` payload, then logs `GNRL probe PASS` or a
fail-closed error. `BA2LIMITSF_PROBE_GENERAL=0` or `1` overrides the INI key.
The probe validates exact constructor/read/destructor bytes and all seven
stream-vtable slots for the running executable before making an engine call.

`ProbeTexture` is also separately opt-in and requires diagnostics. It captures
the exact `T259.ba2` entry for
`textures/sky/houdiniclouds/white_color.dds`, binds to the full logical index
assigned by the running ArchiveLayer (index 260 in the isolated fixture; the
filename ordinal is not assumed), validates the dynamic stream array plus the
full-index stream and metadata sidecars, and holds an intrusive reference to
that exact archive stream. A
delayed worker then validates the running executable's LooseFileStream vtable
and `DoReadAt` bytes, requires the fixture's unique 148-byte archive length, and
reads the exact 24 bytes at offset `0x50` (SHA-256
`4551E900E76EEA6B3B18E22E4E0E1DA4EF024C8923F3531FE140FE92A164B906`).
It logs `DX10 headless probe PASS` or a fail-closed error before renderer
startup. `BA2LIMITSF_PROBE_TEXTURE=0` or `1` overrides the INI key.

The headless DX10 probe intentionally does not increment the two live
TextureLoad diagnostic events. Its PASS proves overflow archive-byte retrieval
and sidecar metadata resolution without a GPU; the regular ten-path PASS still
requires Starfield itself to execute the patched TextureLoad stream-selection
and metadata-consumer sites.

`BA2LIMITSF_DIAGNOSTICS=0` or `1` overrides the INI for one launched process.
With diagnostics enabled, successful-path hits are recorded only for logical
archive indices `256..65534`. Real detected failures remain reportable even when
diagnostics are disabled. Hot paths use fixed atomic counters, and the generic
diagnostic notifier logs at most the first hit and first failure for each path.
The ten required paths are:

- GNRL archive registration and accepted entry mapping;
- GNRL synchronous, asynchronous, async-reader, and replication retrieval;
- DX10 archive registration and accepted entry mapping;
- DX10 stream selection and metadata retrieval.

At `kPostDataLoad`, the log contains an `INCOMPLETE` checkpoint showing which
paths have not yet run. Once all ten paths have handled overflow content, it
prints exactly one of:

```text
[diag] PASS: all 10 overflow paths were exercised with zero failures
[diag] FAILED: all paths were exercised, but ... failures were recorded
```

The preferred log is `Documents\My Games\Starfield\SFSE\Logs\BA2LimitSF.log`
(or the profile-specific equivalent under a mod manager). If that directory or
file cannot be created or opened, the plugin falls back to
`Desktop\BA2LimitSF.log`. If neither location is writable, it continues without
a file log; logging failure never disables the archive-limit hooks or prevents
the game from starting. The ten-path PASS proves
full-index selection and non-null GNRL streams/registered DX10 metadata. The
separately labeled GNRL and DX10 probe PASS lines additionally validate known
bytes returned from the selected overflow archives. Disable diagnostics after
the test.

## Reading the log

A normal successful startup contains the selected exact runtime manifest, the
trampoline usage, and `BA2 archive limit extended`. Registration of the first
archive above index 255 also produces one bounded message for that archive type.
At `kPostDataLoad`, the plugin always prints the observed totals for the two
independent registries, for example:

```text
BA2 archive registry at kPostDataLoad: GNRL=312 (56 overflow), DX10=285 (29 overflow)
```

This confirms that the hooks installed and that the listed overflow slots were
registered. With diagnostics enabled, `HIT` lines additionally prove specific
overflow paths were used, while any `FAILURE`, `FAILED`, or `FAILED AFTER PASS`
line must be reported. A ten-path `PASS` is the strongest result. `INCOMPLETE`
with zero failures is not an error; it means that play session did not exercise
every specialized synchronous, asynchronous, replication, and texture path.
The checkpoint is written only once, and each successful path logs only its
first hit. Repeated successful reads do not keep appending lines, so the log may
remain unchanged for the rest of a long play session. A newly reached path or
the first detected failure for a path will still add a line.

The normal release contains no INI. The separate tester package enables
successful-path diagnostics but leaves both fixture probes disabled:

```ini
[Diagnostics]
Enabled=1
ProbeGeneral=0
ProbeTexture=0
```

This is the correct configuration for testing a user's own load order. The two
probes must only be enabled with the exact generated G258/T259 fixture.

## Validation status

The sidecar storage, diagnostic recorder, concurrency, and boundary invariants
have automated tests. The DLL build and both 29-site manifests have been
verified against their respective 1.16.236.0 and 1.16.244.0 executable code.

The isolated 1.16.236.0 live test loaded 260 GNRL plus 260 DX10 fixture
archives. It read the exact 37-byte G258 payload from full index 258, exercised
GNRL synchronous, asynchronous, and replication retrieval, and exercised both
live DX10 consumers at full index 272. The checkpoint recorded 1,757,274
overflow-path hits across 9/10 instrumented paths with zero core diagnostic
failures; only the specialized GNRL async-reader variant was not naturally
reached during that title-screen run. The dynamic-index DX10 probe separately
identified T259 at full index 260 and read its exact 24-byte payload from the
148-byte archive stream.

The Starfield 1.16.244.0 executable used for verification passes all 29 exact
patch-span guards and the runtime-independent state, diagnostics, and probe
tests. A tester's real load order also live-loaded 350 GNRL archives (94
overflow) and 277 DX10 archives (21 overflow). The checkpoint recorded 165,402
GNRL accepted-entry events, 6,168 DX10 accepted-entry events,
synchronous/asynchronous/replication GNRL retrieval, and 183,230 diagnostic
hits with zero failures. Later play exercised both live DX10 stream-selection
and metadata consumers at full archive index 276. The session therefore covered
9/10 instrumented overflow paths with no failures; only the specialized GNRL
async-reader path was not naturally reached. The fixture-specific known-byte
probes were not run during this 1.16.244 session.

## Credits

The Fallout 4 extended-archive work in Daytripper4 by mith077 was used as a
reference while Starfield's layouts and code paths were independently derived.
See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for its MIT notice and
other dependency information.
