# vmware-mks-spv-fix

A minimal Vulkan implicit layer that prevents **VMware Workstation `mksSandbox`** from crashing (`SIGSEGV`) on Linux AMD **Mesa RADV** when running hardware-accelerated Chromium/Brave/WebGL inside a Windows 11 guest.

Zero external dependencies beyond `gcc`. Strictly opt-in via `VMWARE_SPV_FIX=1` so it never affects other Vulkan applications.

## Root Cause

When a guest browser forces hardware acceleration (e.g., `--ignore-gpu-blocklist --use-angle=d3d11`) on `VMware SVGA 3D`, VMware's DX11→SPIR-V translator in `mksSandbox` can emit a dead duplicate `OpBranch` instruction right after a basic block has already been terminated:

```spirv
       OpBranch %226
       OpBranch %361    ; error: Branch must appear in a block
%363 = OpLabel
       OpBranch %361
%361 = OpLabel
```

1. **VMware `mksSandbox`** emits invalid SPIR-V (`spirv-val`: `Branch must appear in a block`).
2. **Mesa RADV** calls `spirv_to_nir()` in `src/amd/vulkan/radv_shader.c`, which rejects the invalid shader and returns `NULL`.
3. **RADV** does not check `if (!nir)` before writing `nir->info.internal |= is_internal;` (`or %r15b, 0x40(%rax)`), causing a `SIGSEGV` (`signal 11`, `addr 0x40`) that kills the whole VM.

Because `vmware-vmx` is setuid root, `LD_PRELOAD` is stripped before `mksSandbox` starts — a Vulkan implicit layer is loaded directly by the Vulkan loader inside `mksSandbox` and passes through cleanly.

## Tested Environment

- **Host:** Ubuntu 24.04.5 LTS, kernel `6.17.0-40-generic`
- **GPU:** AMD Radeon (TM) Pro VII / MI50 (`gfx906`, RADV `VEGA20`)
- **Mesa:** `26.2.6` and `26.3.2` (`radv_shader.c:547`)
- **VMware Workstation:** `26.5.0` (`build 25993741`)
- **Guest:** Windows 11 IoT Enterprise LTSC 2024, `2560x1440 @ 170Hz`, Brave `--ignore-gpu-blocklist --use-angle=d3d11`
- **Verified workload:** `brave://gpu` and `volumeshader_bm` (`cznull.github.io/vsbm`) — 5 invalid shaders sanitized live with zero crashes:
  - `93792 -> 93784 bytes`
  - `102040 -> 102032 bytes`
  - `151852 -> 151844 bytes`
  - `160100 -> 160092 bytes`
  - `95124 -> 95116 bytes`

## Build & Install

```bash
git clone https://github.com/namnguyen0503/vmware-mks-spv-fix.git
cd vmware-mks-spv-fix
make && make install
```

This installs:
- `~/.local/lib/vmware-spv-fix/libVkLayer_vmware_spv_fix.so`
- `~/.local/share/vulkan/implicit_layer.d/VkLayer_vmware_spv_fix.json`

No `sudo` required and system Mesa is untouched.

## Usage

Launch VMware with `VMWARE_SPV_FIX=1`:

```bash
VMWARE_SPV_FIX=1 vmware
```

Optional logging of patched shaders:

```bash
VMWARE_SPV_FIX=1 VMWARE_SPV_FIX_LOG=/tmp/spv_fix.log vmware
```

To verify the layer is loaded inside a running VM:

```bash
grep spv_fix /proc/$(pgrep -n mksSandbox)/maps
```

## Uninstall

```bash
make uninstall
```

## License

MIT
