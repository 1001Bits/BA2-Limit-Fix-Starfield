# Starfield BA2 archive-limit research

## Result

Starfield has **256 addressable BA2 archive slots** in the affected archive
registries. The valid archive indices are `0..255`; the first archive that
cannot be represented is the 257th.

This is a structural limit, not a single `cmp 256` instruction:

- ordinary `GNRL` archive entries store their archive index in one byte and
  their registry owns three fixed 256-element arrays;
- streamed `DX10` texture entries also store their archive index in one byte;
- Starfield's texture registry has a dynamic stream array, but still has two
  fixed 256-element per-archive metadata arrays and explicitly truncates the
  selected archive index to eight bits.

Some modding discussions call this a 255-archive limit. That is an indexing or
sentinel convention. The inspected executable has 256 physical slots and can
represent indices through `0xFF`; failure starts when the next index is `0x100`.

The exact binaries and independent mapping evidence audited here are:

| Runtime | Evidence | SHA-256 |
| --- | --- | --- |
| `1.16.236.0` | Installed Steam executable | `1D1409CA898CA596A3A605F3EBC5347F72CFD6E47E38020DEC158EC9BDD7D351` |
| `1.16.244.0` | Supplied executable used for exact span checks | `0A6FFDBF2D8BC8BCA010DFCC0A5F953EE2FD8F2036EDBB8BD6DD781BDCA21DFC` |
| `1.16.244.0` | Unpacked-executable identity behind the Address Library/fingerprint set | `A100FCF3982047E29AE79D5F04A4CB0011641E08292F3431CCB9AC81FC63D3AC` |

Both images use base `0x140000000`. For `1.16.244`, all 29 exact hook spans
matched and 287/287 surrounding official-target function fingerprints in the
ArchiveLayer/TextureLoad region matched the supplied executable. The involved
ordinary functions also retained identical sizes and canonical instruction
semantics. This verifies that the port is based on the target code, not merely
on a version number or assumed RVA delta.

## Implemented result

The repository now contains an SFSE plugin implementation with these bounds:

| Property | Value |
| --- | ---: |
| Native physical slots | `256` (`0..255`) |
| Extended logical indices | `0..65534` (`0x0000..0xFFFE`) |
| Addressable slots per affected registry | `65,535` (theoretical ceiling) |
| Reserved invalid/sentinel index | `65535` (`0xFFFF`) |
| Supported executables | Starfield `1.16.236.0` and `1.16.244.0` |

The implementation uses stable, lazily allocated sidecar pages rather than
changing native object sizes. Both archive families use the 12-byte
`BSResource::ID` as the key for their full 16-bit entry index:

- ordinary `GNRL` state extends synchronous streams, asynchronous streams,
  archive-name IDs, and entry indices;
- streamed `DX10` state extends archive-name IDs, per-archive metadata, and
  entry indices while retaining the engine's dynamic stream array.

No native slot is repurposed. No high byte is hidden in
`chunkOffsetOrType`, and the DX10 chunk tail containing the on-disk
`0xBAADF00D` marker is left untouched.

Each supported runtime has its own **29-site exact-byte hook manifest**:

| Family | Sites |
| --- | ---: |
| Ordinary Archive2 registry and consumers | `18` |
| Texture ArchiveLayer registry | `9` |
| TextureLoad stream/metadata consumers | `2` |
| **Total** | **`29`** |

Every site carries the expected bytes for its selected runtime. Installation
first gates on the executable version, stages all three families, and
preflights all 29 sites. It then commits them as one transaction; a write
failure rolls back already written sites. A preflight mismatch changes no
Starfield instruction.

## Ordinary Archive2 registry

Starfield `1.16.236` and `1.16.244` retain the same relevant Fallout 4-style
`BSResource::Archive2::Index` layout:

| Offset | Field |
| ---: | --- |
| `+0x0010` | name/index scatter table |
| `+0x0030` | `dataFiles[256]` (`8` bytes each) |
| `+0x0830` | `asyncDataFiles[256]` (`8` bytes each) |
| `+0x1030` | archive-name `ID[256]` (`12` bytes each) |
| `+0x1C30` | 32-bit archive count |
| `+0x1C38` | archive-entry B-tree |
| `+0x1C58` | lock |
| `+0x1C60` | end of object |

The constructor at RVA `0x27E0140` initializes both pointer arrays with a
count of `0x100`, loops over `0x100` 12-byte IDs, and zeroes the count at
`+0x1C30`.

The add-stream routine at RVA `0x27DFA10` uses the supplied 32-bit index
without a bounds check:

- `+0x30 + index * 8` for the synchronous stream;
- `+0x830 + index * 8` for the asynchronous stream;
- `+0x1030 + index * 12` for the name ID.

At index 256 those writes overlap the next array, the first name ID, and then
the count/B-tree area. This is memory corruption, not a clean rejection.

The entry-loading routine at RVA `0x27DFB80` truncates its 32-bit archive
index with this instruction at RVA `0x27DFC6E`:

```text
44 88 75 B8    mov byte ptr [rbp-48h], r14b
```

The resulting Archive2 entry header is still:

| Offset | Field |
| ---: | --- |
| `+0x00` | 12-byte resource ID |
| `+0x0C` | 8-bit archive index |
| `+0x0D` | 8-bit chunk count |
| `+0x0E` | 16-bit chunk offset/type |

Retrieval paths at, among others, RVAs `0x27E3158`, `0x27E3C51`,
`0x27E3F3A`, and `0x27E5201` zero-extend that byte and directly index the
fixed stream arrays. All such consumers have to be changed together.

## Starfield texture registry

Starfield no longer uses the exact Fallout 4 `TextureIndex` class. The
equivalent is `BSTextureStreamer::ArchiveLayer`, whose constructor is at RVA
`0x24909D0` and whose object size is `0x10B8`.

The relevant root-object layout is:

| Offset | Field |
| ---: | --- |
| `+0x0018` | archive-name scatter table |
| `+0x0038` | dynamic data-file array count |
| `+0x003C` | dynamic data-file array capacity |
| `+0x0040` | dynamic data-file array pointer |
| `+0x0048` | archive-name `ID[256]` (`12` bytes each) |
| `+0x0C48` | per-archive 32-bit format/codec metadata `[256]` |
| `+0x1048` | texture-entry B-tree |
| `+0x1060` | registry lock/state begins |
| `+0x1070` | registry read/write lock |

The additional fixed array at `+0xC48` is Starfield-specific and is not
handled by Daytripper's Fallout 4 implementation. Its exact format/codec
semantic name is not yet proven, but construction and clear paths establish
that it is a real parallel per-archive table, not spare padding. Its four-byte
elements also cannot hold an x64 overflow pointer, which rules out copying the
slot-255 trick literally for this table.

The texture archive/entry registration routine is at RVA `0x2491020`:

- it obtains either an existing archive index or the current 32-bit count;
- at RVA `0x24911B9`, it stores only `r12b` into entry offset `+0x0C`;
- at RVA `0x24912DF`, `movzx ebp, r12b` explicitly reduces the selected index
  to `index & 0xFF` before updating the per-archive tables;
- it writes the per-archive metadata at `+0xC48 + index * 4`.

Consequently the 257th texture archive aliases index zero. Unlike the ordinary
registry, this path masks the index before it reaches the fixed arrays, so it
typically replaces or mismatches archive zero instead of immediately writing
past the object. Subsequent texture reads can use offsets with the wrong data
file, which can still produce bad assets or crashes.

Starfield `DX10` chunks remain 24-byte records. The final four bytes are the
on-disk `0xBAADF00D` marker (called `padding` in the Fallout 4 CommonLib
definition). Daytripper reuses that field for extended texture-index bits.
The Starfield implementation does **not** do this: it resolves the complete
index from the entry ResourceID at the two texture-load stream/metadata
consumers, so descriptor copies naturally retain the lookup key and no stolen
padding is required. The full-index mapping is committed only after the lower
B-tree operation accepts the entry: its `AL=1` result means a fresh node was
copied internally, while `AL=0` means the caller must copy over the retained
duplicate node. The guarded decision span at `0x24912AC` (`0x248F02C` on
1.16.244) handles both successful shapes without committing failed parses.

## Stable Address Library anchors

These function starts have stable Address Library IDs in the local
`1.16.236`, `1.16.242`, and `1.16.244` databases. Inner instruction offsets
are not stable and require per-runtime signature validation.

| Purpose | ID | 1.16.236 RVA | 1.16.242 RVA | 1.16.244 RVA |
| --- | ---: | ---: | ---: | ---: |
| Texture ArchiveLayer constructor | `128364` | `0x24909D0` | `0x2490C80` | `0x248E750` |
| Texture deleting destructor | `128365` | `0x2490C00` | `0x2490EB0` | `0x248E980` |
| Texture destructor body | `128367` | `0x2490C90` | `0x2490F40` | `0x248EA10` |
| Texture event handler | `128368` | `0x2490D60` | `0x2491010` | `0x248EAE0` |
| Texture entry/archive registration | `128370` | `0x2491020` | `0x24912D0` | `0x248EDA0` |
| Archive name-to-index lookup | `137188` | `0x27DF900` | `0x27DFBB0` | `0x27DD230` |
| Archive stream registration | `137189` | `0x27DFA10` | `0x27DFCC0` | `0x27DD340` |
| Archive entry registration | `137190` | `0x27DFB80` | `0x27DFE30` | `0x27DD4B0` |
| Archive registered-event handler | `137191` | `0x27DFD70` | `0x27E0020` | `0x27DD6A0` |
| Archive clear routine | `137192` | `0x27DFEB0` | `0x27E0160` | `0x27DD7E0` |
| Archive deleting destructor | `137194` | `0x27E0030` | `0x27E02E0` | `0x27DD960` |
| Archive manager/index constructor | `137197` | `0x27E0140` | `0x27E03F0` | `0x27DDA70` |

## Implemented extension design

The logical address-space target is **65,535 slots per affected registry**
(`0..0xFFFE`). This is a theoretical index ceiling rather than a practical
load-order claim. The engine's small scatter tables encode indices in 16 bits
and use `0xFFFF` as an empty/sentinel value, so advertising 65,536 would be
incorrect even though a `uint16_t` has 65,536 bit patterns.

The implementation applies the following design.

### 1. Virtualized fixed registry storage

Plugin-owned sidecar state is keyed by the owning `Archive2::Index*` or
`ArchiveLayer*`. The overflow storage uses fixed 256-element pages, so returned
element addresses do not move during growth.

- Ordinary archives need extended synchronous streams, asynchronous streams,
  and 12-byte archive-name IDs.
- Texture archives can keep using the engine's dynamic stream array, but need
  extended 12-byte IDs **and** extended 32-bit format/codec values.
- Create state lazily or from the constructors, and remove it from clear and
  destructor paths.

This preserves all 256 native slots and avoids storing a plugin CRT object in
an engine field.

### 2. ResourceID-keyed 16-bit entry indices

Each retained B-tree entry is mapped from its 12-byte ResourceID to a full
16-bit archive index. The engine still receives the low byte in its native
entry field for layout compatibility, but every patched stream-selection path
resolves the sidecar value. TextureLoad retains the ResourceID in its copied
descriptor, allowing its stream and metadata consumers to resolve the same
sidecar without modifying the descriptor or chunk layout.

### 3. Producers and consumers

The 29-site manifest covers these semantic families:

- constructors, clear routines, and destructors for both registries;
- archive stream/async-stream/name-ID/format registration;
- archive-name lookup and duplicate-archive replacement;
- ordinary entry creation and B-tree insertion;
- synchronous and asynchronous ordinary retrieval;
- clear-registry event paths;
- texture entry creation and the unified fresh/duplicate accepted-entry commit;
- the central TextureLoad stream-selection and per-archive metadata reads used
  by initial loads and subsequent streaming work.

Starfield keeps the ResourceID in the copied TextureLoad descriptor, so those
two terminal consumers can recover the full index directly. This avoids the
larger family of descriptor-copy, request-propagation, and padding-preservation
hooks required by Daytripper's embedded-high-byte design.

The implemented split is 18 ordinary Archive2 sites, 9 ArchiveLayer registry
sites, and 2 TextureLoad consumer sites. Porting only the array write or
removing the `movzx` at `0x24912DF` would remain unsafe.

### 4. Versioned, transactional installation

The plugin rejects every runtime other than `1.16.236.0` and `1.16.244.0`. It
selects a separate exact-RVA, exact-original-byte manifest rather than claiming
that an Address Library function anchor proves inner-site compatibility. All
required sites are preflighted before the first write, committed together, and
rolled back if a later write fails.

### 5. Clean upper bound

Archive index `0xFFFF` is rejected rather than wrapped or truncated. Therefore
each affected registry has 65,535 addressable logical indices: index zero
through index `0xFFFE`.

## Plugin base and installation

The root project uses pinned CommonLibSF and commonlib-shared revisions plus the
small patches under `patches/`. `tools/Prepare-CommonLibSF.ps1` prepares the
tested dependency tree at `external/CommonLibSF`; `CommonLibSFPath` can instead
point to an equivalent prepared checkout.

The implementation uses:

- `SFSE_PLUGIN_LOAD` / `SFSE_PLUGIN_VERSION` and `SFSE::Init`;
- the patched CommonLibSF checkout and its local CMake shim;
- `REX::FModule::GetExecutingModule().GetFileVersion()` for runtime gating;
- exact raw-byte validation before writing;
- installation directly during plugin load, before game-data/archive parsing.

Build and run the automated state tests with:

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

The post-build staging directory contains `BA2LimitSF.dll` and its PDB under
`package\SFSE\Plugins`; distribution archives likewise omit a leading `Data`
directory. The normal Release archive has no INI. The separately labeled Tester
archive adds `BA2LimitSF.ini` with diagnostics enabled and both fixture probes
disabled. Install the selected package through a mod manager or place its
`SFSE\Plugins` contents under Starfield's `Data` directory, then launch through
`sfse_loader.exe`.

## Required validation

The automated tests cover stable overflow-page addresses, the `0xFFFE` final
slot, the `0xFFFF` sentinel, clearing, and concurrent page creation. They do
not replace live engine validation. An isolated 1.16.236.0 run loaded 260 GNRL
and 260 DX10 fixture archives and exercised real reads above the native
boundary. A 1.16.244.0 tester load order subsequently loaded 350 GNRL archives
(94 overflow) and 277 DX10 archives (21 overflow). Its checkpoint recorded
165,402 GNRL accepted-entry events, 6,168 DX10 accepted-entry events,
synchronous, asynchronous, and replication GNRL retrieval, and 183,230
diagnostic hits with zero failures. Later play exercised both live DX10
stream-selection and metadata consumers at full archive index 276. The session
covered 9/10 instrumented paths; only the specialized GNRL async-reader path was
not naturally reached. The fixture-specific known-byte probes were not run in
that 1.16.244 session.

Build test sets that cross the boundary with unique, observable assets in both
archive types:

1. indices 254, 255, 256, and 257 for ordinary BA2s;
2. the same boundary for streamed texture BA2s;
3. mixed ordinary and texture archives;
4. synchronous and asynchronous ordinary reads;
5. texture prefetch, initial mip load, background streaming, and mip upgrades;
6. duplicate resource names and archive load-order replacement;
7. clear/reload events and clean shutdown/destruction;
8. concurrent archive registration and texture streaming;
9. the explicit `0xFFFE` last valid index and clean rejection of `0xFFFF`.

The opt-in diagnostic mode records the first overflow hit for each live
registration, entry, and retrieval path. Detected failures are recorded and
first-notified even when successful-path diagnostics are disabled. It emits a
PASS only after all ten instrumented paths have processed indices `256..65534`
without a recorded error. A test is only successful when assets from archives
beyond the boundary are actually read, not merely when the title screen starts;
verify a known payload/hash or unmistakable rendered texture as the final
content check.

The GPU-independent DX10 probe identifies the exact `T259.ba2`
`textures/sky/houdiniclouds/white_color.dds` entry by ResourceID and chunk
layout, then captures the full logical index assigned by the running
ArchiveLayer. It deliberately does not equate the `259` filename ordinal with
that logical index: the isolated 1.16.236 run already had one texture stream in
slot zero, so `T259.ba2` occupied logical index 260. Unrelated overflow entries
and registrations are ignored until the exact target is seen.

Read-only inspection of that run also resolved the stream-layout ambiguity.
Every populated ArchiveLayer file slot used the MSVC RTTI type
`BSResource::LooseFileStream`; 1.16.236 used vtable RVA `0x4DA1260` and
1.16.244 statically resolves the same type at `0x4D9D180`. ArchiveLayer retains
the stored stream with `+0x1000` at object offset `+0x10` and its clear loop
releases the same field, exactly matching the probe's intrusive hold. The
64-bit archive length is at `+0x08`.

## Lessons from the Fallout 4 reference

Daytripper4 by mith077 provided a valuable Fallout 4 reference, but Starfield
required its layouts and code paths to be independently derived. The reference
also highlighted several implementation risks to avoid:

- it repurposes native slot 255 as a `std::vector*`;
- returning vector-element references after unlocking permits a later resize
  to invalidate them;
- patch installation is not atomic and does not verify original signatures;
- at least one texture name-ID accessor appears to copy a reference (`auto`)
  before writing, instead of retaining it (`auto&`);
- one async path explicitly still obtains only an 8-bit index;
- it has no automated functional test that actually reads archives above 256.

The Starfield plugin uses stable sidecar storage, exact byte validation, and
an all-or-nothing installer. The 1.16.236.0 fixture supplied live overflow
registration, entry, GNRL sync/async/replication, DX10 stream/metadata, and
known-byte GNRL/DX10 probe coverage. The specialized GNRL async-reader path was
not naturally reached. A separate 1.16.244.0 tester load order supplied live
GNRL and DX10 registration/entry coverage, GNRL synchronous, asynchronous, and
replication retrieval, and both live DX10 consumers with zero failures. That
session also reached 9/10 paths, with only the specialized async-reader unseen.
