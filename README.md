# UniXNU-sdm710-common

Shared Qualcomm **SDM710** (Snapdragon 710 / Kryo 360) support for UniXNU device ports.

This repository is the pure SoC layer of the format 2 device model: it holds the hardware data
and shared platform kits that SDM710 boards have in common, so each device repository only states
its own wiring.

| Path | Contents |
| --- | --- |
| `soc.toml` | SoC profile: identity, hardware source, shared and optional component selection |
| `dts/sdm710.dtsi` | Shared GIC-500, EL1 virtual timer (INTID 19), PSCI, counter, and disabled SoC controller nodes |
| `configs/sdm710.config` | Shared kernel configuration (currently empty on purpose) |
| `patches/xnu/series` | Shared XNU patch series (`native-smp-secondary`, `sheng-platform-power`) |
| `kits/Sdm710Platform/ipc/` | Board-independent SDM710 IPC kits (`Sdm710Qmp`, `Sdm710Smem`, `Sdm710Rfsa`, `Sdm710Rmtfs`, `Sdm710Servreg`) + host unit tests |

## Scope

The profile describes what has been **measured on hardware**, not what the vendor tree claims:

- **GIC-500 (GICv3)**: GICD `0x17a00000`/`0x10000`, GICR `0x17a60000`/`0x100000`, stride `0x20000`.
- **Architectural counter**: `19200000` Hz (Qualcomm XO).
- **SMP8 Kryo 360 (6E + 2P)**: PSCI through SMC; eight cores at Affinity1 `0x000`–`0x700`, boot CPU `0x000`.
- **EL1 virtual timer**: **GIC PPI 3 / INTID 19**, not the architectural PPI 27 that Apple silicon uses (requires `armcpu-timer-intid=19` in `ArmCpu`).
- **GIC SPI IPI under dual security states**: Qualcomm EL3/TZ owns `IGROUPR`; non-secure SPI IPI setup in `ArmCpu` must check `GICD_CTLR.DS` and issue `dsb sy` after disabling/masking SPI IPIs.
- **Verified SoC controller bases**: UFS host `0x01d84000`/`0x3000`, Adreno 616 GPU `0x05000000`/`0x9b000`, GPU SMMU `0x05040000`/`0x10000`, AOP QMP mailbox `0x0c300000`/`0x100000`, APPS SMMU `0x15000000`/`0x80000`, SMEM `0x86000000`/`0x200000`, TCSR spinlock `0x01f43000`.
- **GPU SMMU (`ArmSmmu4K`) hardware quirk**: On the SDM710 Adreno 616 SMMU (`0x05040000`), `S2CR` reads back `CBNDX = 0xff` when `TYPE = FAULT`; stream verification and fault readback must mask `0xff`.
- **GPU & Video status**: Adreno 616 runs via `AdrenoMetal -> Metal2Vulkan -> Turnip` (upstream `NativeMetal` targets A740/A750). Hardware H.264 decode/encode via SDM710 Venus remains deferred (`VTCopyVideoEncoderList` reports zero H.264 encoders on iOS 16.7.16 without Apple AVE / Venus HW).

## Host verification (`kits/Sdm710Platform/ipc`)

```sh
c++ -std=c++17 -O2 -Wall -Wextra -Werror \
  kits/Sdm710Platform/ipc/Sdm710Smem.cpp \
  kits/Sdm710Platform/ipc/Sdm710Rfsa.cpp \
  kits/Sdm710Platform/ipc/Sdm710Rmtfs.cpp \
  kits/Sdm710Platform/ipc/Sdm710Servreg.cpp \
  kits/Sdm710Platform/ipc/test_sdm710_ipc.cpp \
  -o /tmp/test_sdm710_ipc && /tmp/test_sdm710_ipc
```

## Use from a device repository

```toml
# feeds.toml
[[source]]
name = "sdm710"
kind = "soc"
git = "https://github.com/Lcryolite/UniXNU-sdm710-common"
commit = "<reviewed commit>"
```

```toml
# board.toml
[board]
soc_source = "sdm710"

[device_tree]
source = "device:dts/<board>.dts"
include_dirs = ["soc:dts"]

[kernel]
config_fragments = ["arch:configs/common.config", "soc:configs/sdm710.config", "os:configs/ipados.config"]
patch_series = ["arch:patches/xnu/series", "soc:patches/xnu/series", "os:patches/xnu/series", "device:patches/xnu/series"]
```

The board DTS includes the DTSI and adds its memory node, its CPU children and its exported
peripherals:

```dts
/dts-v1/;
#include "sdm710.dtsi"
```

## Verified devices

| Device | Repository | Verified SoC State |
| --- | --- | --- |
| Xiaomi Mi 8 SE (`sirius`) | `UniXNU-sirius` | Source kernel reaches IOKit; platform expert and boot-progress console on hardware |
| realme X (`RMX1901`) | `rmx1901_xnu` (`ios16` @ `efa8779`, UniXNU `733ec93`) | Darwin 22 / iOS 16.7.16 (20H392) SMP8 Edge (`8/8` cores, INTID 19, SPI IPI), Adreno 616 + GPU SMMU `CBNDX=0xff` mask (`340/340` Metal submits in Attempt 15, `diagnostic-passed`), VSync/Wave 1, ADSP, MPSS WLAN lifecycle, AKS, and post-peripheral VM/SMP8/APFS recheck verified on hardware (visual UI, interactive touch, Venus HW video, and cellular remain unverified/deferred) |

## Documentation

- [SoC support](https://unixnu.com/porting/soc-support)
- [Device tree](https://unixnu.com/porting/device-tree)
- [Device repository](https://unixnu.com/porting/device-repository)

## License

BSD-2-Clause-Patent for repository metadata and `Sdm710IpcOps.h`; individual IPC modules carry their original SPDX headers (`GPL-2.0-only`).
