# kw_plugin_pacing

Licensed under **GPLv3**, with a game interoperability permission. See
[LICENSING.md](LICENSING.md) for scope, source-distribution obligations and
[third-party notices](THIRD_PARTY_NOTICES.md).

Universal native-wait Sleep(1) and timer policy for human and bot processes.

The BIG archive index is configured separately in `kw_pacing.ini`.
`archive_index=1` enables indexed archive traversal by default, including
wildcard searches. Unsupported or changed archive directories fall back to the
game's original traversal.
`archive_index_shadow=1` checks indexed candidates while always returning the
original results, and takes precedence if both options are set. Shadow mode
defaults to 0; set `archive_index=0` to use stock traversal. Archive settings
work independently of the `enabled` native-wait setting.
Changes apply after restarting the game. An upstream `kw-unchained.toml` or
installer identity file beside the engine or loader conservatively disables
this hook to avoid an overlapping upstream patch, including when that upstream
installation has disabled the feature.
The same plugin performs its upstream-marker check during the loader's optional
early probe. Its normal pacing and archive patch preparation and activation
still run in the normal phase. Use a modloader version that supports the
`early_probe` manifest field.
The index is rebuilt in memory and bounded; it does not write a persistent cache.
The current implementation retains at most 64 archive slots and budgets an
estimated 16 MiB for their index data. Allocation overhead and transient rebuild
memory are additional. Unusual names and unsupported layouts use the stock path.
The index has been tested in Wine; native Windows coverage remains limited.

`fast_refpack=1` enables complete-buffer and guarded streaming
command, literal, back-reference and final-window flush acceleration; unsupported cases use the game decoder.
`fast_refpack=2` compares the complete-buffer candidate against the game and
returns the game's result; streaming stays on the stock path. Both modes defer to
an identified kw-unchained installation. The default is `1`; set it to `0` to
use the stock decoder. Restart to change it.
The complete-buffer path can retain up to 4 MiB of reusable scratch memory;
if allocation fails, the buffer is busy, or a larger output is requested, it
uses the bounded portable fallback. SSE2 is selected only when Windows reports
it available; AVX2 is likewise selected only when supported by the OS and CPU.

## Layout and build

Production implementation is under `src/`; supported/public or compatibility
headers are under `include/`. Generated files go only to ignored `build/`:
`build/bin` for DLLs/executables, `build/lib` for libraries, `build/obj` for
objects/dependency files, `build/config` for copied configuration templates.

### Linux prerequisites

Use Bash, GNU Make 4.3+, native GCC/G++ (C++17 for bundle staging), and the
32-bit Windows MinGW-w64 toolchain (`i686-w64-mingw32-gcc`,
`i686-w64-mingw32-g++`, `i686-w64-mingw32-ar`).
For Debian/Ubuntu, install `build-essential mingw-w64`. Wine is only needed
to run the game or Windows test executables. No game files are needed to compile.

A checkout of **kw_modloader** is the required SDK dependency. Build it first:

```sh
export KWMOD_SDK_ROOT=/path/to/kw_modloader
make -C "$KWMOD_SDK_ROOT" -j2
```

Then, from this plugin's directory:

```sh
make -j2
make sdk-paths
make bundle
```

For relocated checkouts set `KWMOD_SDK_ROOT=/path/to/kw_modloader`.
It is the only mandatory SDK dependency: generic loader contracts and KW engine support
are both in its `include/` tree. Environment variables and Make arguments work.
`KWMOD_BIN_DIR` and `KWMOD_LIB_DIR` select matching SDK build artifacts;
`sdk-build` builds missing/stale SDK artifacts before linking. Compiler overrides
are `WINDOWS_CC`, `WINDOWS_CXX`, `WINDOWS_AR`; `BUILD_DIR` selects plugin output.

Run `make bundle` (or `make stage`) to assemble `build/bundle/` with this
plugin's DLLs, configuration and manifest in their engine-root-relative layout.
Override `BUNDLE_DIR=/path/to/staging` if needed. This is a plugin overlay,
not a standalone loader installation. Developer variants are not included.
Bundle generation replaces only previously staged, unmodified files and
refuses an unowned or locally edited output directory. Do not point it at an
installed game. See the loader's `docs/BUNDLES.md` for composition details.

Build and staging targets do not install into a game or overwrite user settings.
Use matching loader/SDK artifacts and preserve customized INIs when installing.
Runtime loading uses `.kwplugin` manifests; configuration uses `.ini` files.

### Manual installation

**kw_modloader must be installed for this plugin to load.** With the game closed,
copy the loader's `build/bundle/` contents into the engine directory containing
`cnc3ep1.dat` (normally `RetailExe/1.2`). Then copy this plugin's
`build/bundle/` contents into that same directory, retaining the `plugins/`,
`docs/` and `licenses/` layout. The runtime files are:

```text
RetailExe/1.2/
  winmm.dll
  kw_runtime.dll
  kw_engine.dll
  plugins/
    kw_pacing.dll
    kw_pacing.kwplugin
    kw_pacing.ini
```

Preserve your customized INI when upgrading; merge new settings from the template.
Check `enabled` in the manifest and restart the game after changing settings.
Use `make install DESTDIR=/absolute/path/to/payload` to stage this component.
`DESTDIR` and `BUNDLE_DIR` select dedicated payload directories, never a live game directory.

The current documented build host is Linux. Compiler overrides are retained for
a future documented native Windows build; that workflow is not yet qualified.

## One pacing owner for every role

`kw_pacing` is the native wait-patching provider and requires only the loader SDK.
The manifest uses `roles=any`. The common loader
activates the same plugin in rendered and headless processes.
Only the validated stock zero-duration Sleep call is intercepted. Nonzero
arguments, simulation clocks, logic frequency and network protocols are unchanged.
Engine selectors are dynamically resolved through the loader SDK's shared
engine cache before mutation; there is no fixed-offset fallback or FPS-renderer
layout dependency. The six-byte call is reserved/written through the loader.

All settings are in `plugins/kw_pacing.ini`, beside this plugin:

| Key | Default | Meaning |
| --- | --- | --- |
| `enabled` | `1` | `0`: no native-wait hook, policy publication or timer request; archive/decoder options remain independent. |
| `zero_sleep_delay_ms` | `1` | `1`: forward native Sleep(0) as Sleep(1); `0`: preserve Sleep(0). Nonzero waits are unchanged. |
| `timer1` | `1` | Request Windows 1 ms resolution, balanced on failure/process teardown; failure retains stock resolution. |
| `pacing_diagnostics` | `0` | Optional WAIT timing/CPU samples on the first actual calling thread. |

`[pacing]` supplies universal defaults. Optional `[pacing.rendered]` and
`[pacing.headless]` sections override individual keys. Missing override keys
inherit the common section. Values are startup-only integers; native-wait switches are `0` or `1`.
Managed bots select the loader's headless role even when their own renderer is
enabled; this avoids loading human-controller plugins recursively. For example:

```ini
[pacing]
enabled=1
zero_sleep_delay_ms=1
timer1=1
pacing_diagnostics=0

[pacing.rendered]
enabled=0
```

This example optimizes bots but leaves the human game untouched. Remove the
override to use the same optimization for both. Disable the manifest to omit
the plugin entirely.

FPS automatically excludes a separately reserved wait through the generic
patch broker. Its optional pacing-policy contract adds semantic checks, not a
required runtime provider. Diagnostics go to the loader log: `kw_framework.log`
for the human and `kw_framework-bot-<pid>.log` for each managed bot.

Archive lookup and RefPack options, diagnostic builds and validation contracts
are described in [archive lookup acceleration](docs/ARCHIVE_INDEX.md).
