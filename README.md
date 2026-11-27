# DXVM

**English** | [Bahasa Indonesia](README.id.md)

DXVM is a Vulkan-on-Vulkan ICD for Winlator / Bannerlator. It wraps the device's
real Vulkan driver (Mali blob or PanVK) and advertises the features DXVK needs,
emulating the gaps at runtime. It is not a Vulkan layer: the loader sees DXVM as
the ICD.

## Status

Verified on Mali-G615 MC2 with **DXVK 1.10.3**: D3D8, D3D9, D3D10 and D3D11 all
start and render. DXVK 3.x support is experimental.

## Install

1. Download the latest `dxvm-vX.Y.Z.tzst` from [Releases](https://github.com/danzfadlullah/DXVM/releases).
2. Import it in the in-app Wrapper Manager (or extract `usr/` into the container imagefs root).
3. Select **DXVM** as the Vulkan wrapper for the container/game.

See [installation details](docs/install.md).

## Repository layout

```
src/vulkan/dxvm/   ICD module (copy/apply alongside a Mesa checkout)
tests/dxvm/        entrypoint and dispatch-table checks
scripts/           build, package, release and verification helpers
patches/           small Meson patches for the tested Mesa revision
docs/              detailed guides and records
```

## Build and package

See [build.md](docs/build.md). Android cross-build uses the supplied cross-file
and the Meson patches in `patches/`.

## Details

- [Installation](docs/install.md)
- [Build](docs/build.md)
- [Changelog](CHANGELOG.md) · [Hotfix history](docs/hotfix-history.md)
- [Gap matrix](docs/gap-matrix.md) · [Indonesian](docs/gap-matrix.id.md)
- [Verification](docs/verification.md)
- [Device probe](docs/device-probe.txt)

## Credits

Ported from Mesa, leegao's bionic-vulkan-wrapper, SPIRV-Tools and the Vulkan
Loader. No upstream commits were cherry-picked into this repository. See
[hotfix history](docs/hotfix-history.md) for the full list of changes made
during the port.

AI-generated portions carry the `Generated-by: LLM` commit trailer.

## License

See [LICENSE](LICENSE). Upstream components keep their own licenses.
