.. SPDX-License-Identifier: GPL-2.0

Orange Pi Zero 3W Pro
====================

This board port targets the RK3576 Orange Pi Zero 3W Pro and Linux 7.3.4.
Use ``rk3576-orangepi-zero-3w-pro.dtb``. The ``-aic3104.dtb`` variant enables
an external TLV320AIC3104 codec on the expansion header; it is not required
for HDMI or USB-C DisplayPort audio.

Driver selection
----------------

The default configuration keeps mainline interfaces wherever the hardware
is supported. An upstream submission is distinguished from code already
merged into Linux 7.3 below.

.. list-table:: Hardware paths
   :header-rows: 1
   :widths: 23 30 47

   * - Hardware
     - Kernel interface
     - Implementation
   * - CPU, thermal, RK806, GPIO, UART, I2C, SPI, RTC, IR
     - Standard Linux drivers
     - Mainline drivers and board wiring; board IR keymap added.
   * - SD, eMMC, UFS, PCIe/NVMe, USB
     - MMC, SCSI, PCI, USB
     - Mainline. USB-C uses TCPM/HUSB311 and upstream DWC3/PHY submissions.
   * - GPU
     - DRM Panfrost and Mesa
     - Mainline. Board GPU OPPs use CRU clocks and the RK806 supply.
   * - HDMI, USB-C DP, DSI panel, display audio
     - DRM/KMS and ALSA
     - Mainline with upstream DP/USB PHY submissions, VOP fixes and the
       BSP panel initialization sequence. DSI requires the LCD overlay.
   * - PWM and fan
     - PWM framework, thermal cooling
     - Upstream Rockchip multifunction PWM submission; fan enabled by default.
   * - H.264, HEVC, VP9 and AV1 decoding
     - MPP
     - Rockchip BSP decoder selected in the board device tree.
   * - H.264/HEVC encoding, JPEG, IEP, VDPP
     - MPP
     - Selected 6.12 BSP drivers. Linux 7.3 lacks equivalent RK3576 support.
   * - RGA2-Pro, both cores
     - RGA misc device, librga
     - BSP driver using DMA-buf and the mainline DMA API. The mainline
       RGA driver does not support RK3576 RGA2-Pro.
   * - NPU, both cores
     - DRM accel, Rocket
     - RK3576 Rocket v16 upstream submission. This is not the RKNN ABI.
   * - CAM1 and CAM2, ISP39
     - Media Controller, V4L2, RKAIQ
     - Mainline IMX219/OV5647 sensors with RKAIQ metadata compatibility;
       BSP CIF, ISP39 and camera PHY support where mainline is incomplete.
   * - AP6611S Wi-Fi and Bluetooth
     - cfg80211/SDIO and UART HCI
     - BSP DHD Wi-Fi, mainline MMC power sequencing, rfkill and UART;
       existing firmware and Bluetooth userspace service are reused.
   * - Expansion CAN
     - SocketCAN
     - BSP controller driver through overlays. Classical CAN only;
       CAN FD support is not claimed.

Desktop images use distribution Mesa and the packaged MPP-enabled
FFmpeg, mpv, GStreamer and VA-API userspace. Standard server images
include the same FFmpeg, GStreamer and VA-API codec packages. Minimal
images include the MPP, RGA and camera runtime libraries.
The MPP service is built into the board kernel. The board DTB assigns
the shared decoder to MPP and exposes it through ``/dev/mpp_service``.

Rocket userspace must support the RK3576 v16 UAPI, including its parameter
query and dual-core command layout. The submitter's reference runtime is
https://github.com/gahingwoo/charsiu . Existing ``.rknn`` applications using
``librknnrt`` cannot be used unchanged with this kernel configuration.

On the Zero 3W Pro, Charsiu opened ``/dev/accel/accel0`` as a user in the
``render`` group. An INT8 matrix multiplication matched the CPU reference
byte for byte. Two concurrent Charsiu benchmarks completed and incremented
the interrupts for both NPU cores. The board test used the Rocket v16
backport in this tree.

For GGUF inference on Debian or Ubuntu, install the arm64 package from
https://github.com/gahingwoo/charsiu/releases and run ``charsiu-doctor``
as the desktop user. ``charsiu pull`` can fetch a supported model. Model
weights are distributed separately from the runtime.

Building
--------

From the existing orangepi-build checkout, with its bootloader, firmware
and package caches already populated::

    sudo ./build.sh BOARD=orangepizero3wpro BRANCH=next BUILD_OPT=kernel \
        KERNEL_CONFIGURE=no IGNORE_UPDATES=yes

For a Debian 13 server image::

    sudo ./build.sh BOARD=orangepizero3wpro BRANCH=next BUILD_OPT=image \
        RELEASE=trixie BUILD_DESKTOP=no BUILD_MINIMAL=no \
        KERNEL_CONFIGURE=no IGNORE_UPDATES=yes

``IGNORE_UPDATES=yes`` selects the locally adapted source tree. Until the
kernel port is published in the configured source repository, do not let
the build scripts replace it by fetching a remote kernel branch. These
changes are committed separately in orangepi-build and the nested kernel
repository. The legacy branch uses the 6.12 kernel with the same MPP
multimedia userspace for each image profile and distribution.

The standalone cross-build and package check used for this port is::

    mkdir -p /tmp/zero3wpro-kernel
    cp external/config/kernel/linux-rockchip-rk3576-next.config \
        /tmp/zero3wpro-kernel/.config
    make -C kernel/orange-pi-7.3-rk35xx O=/tmp/zero3wpro-kernel \
        ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- \
        LOCALVERSION=-rockchip-rk3576 olddefconfig
    make -C kernel/orange-pi-7.3-rk35xx O=/tmp/zero3wpro-kernel \
        ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- \
        LOCALVERSION=-rockchip-rk3576 BRANCH=next \
        KDEB_PKGVERSION=1.0.0 KDEB_COMPRESS=xz KBUILD_DEBARCH=arm64 \
        -j$(nproc) bindeb-pkg

With ``BRANCH=next``, the packaging rules use ``dpkg-dev`` and the same
cross toolchain as the kernel build. Packages are emitted in the parent of
the output directory. The image, DTB and headers packages use the existing
orangepi-build names with ``next-rockchip-rk3576``. The boot package hooks
provide a raw ``/boot/Image`` and ``/boot/dtb`` for the existing U-Boot
script. The serial console is ``ttyS0,1500000n8``.

Overlays
--------

Select overlays in ``/boot/orangepiEnv.txt`` and reboot. For example::

    overlay_prefix=rk3576
    overlays=opizero3wpro-cam1 opizero3wpro-cam2

Enable the overlay for each populated camera port. The sensor drivers
identify IMX219 and OV5647 by chip ID. The ``rockchip,alternative-sensors``
property lets the Rockchip CSI PHY complete the media graph with the
detected sensor. CAM1 uses the Samsung DCPHY and CAM2 uses the Innosilicon
DPHY. The existing RKAIQ tuning files for Raspberry Pi Camera Module V1
and V2 are reused. The earlier sensor-specific overlay names are still
available. Select exactly one overlay per connector.

Add ``opizero3wpro-lcd`` for the supported DSI panel. Remove any old
``vpu-mpp`` entry from ``overlays`` when updating the boot configuration.

The UART, I2C, SPI, PWM and CAN overlay names describe their mux selections.
Check the board pinout before combining them. In particular, UART4 M0
conflicts with the onboard Bluetooth UART, PWM1 channel 0 M2 conflicts
with the fan, and PWM2 channel 2 M2 conflicts with the LCD backlight.
Selecting such an expansion function also requires disabling its onboard
consumer; the overlays do not arbitrate conflicting pin assignments.
The AIC3104 variant additionally reserves I2C6 M2 and SAI2 M1 pins.

The ``spi1-m1-cs0-spidev`` overlay enables SPI1 on the M1 pins and creates
``/dev/spidev1.0`` for chip select 0. The kernel matches the overlay's
``rockchip,spidev`` compatible directly. Use the peripheral's own driver
and compatible string where one is available.

RGA accepts DMA-buf file descriptors and pinned ordinary userspace memory.
Import DMA-backed mappings by their DMA-buf descriptor; the unsafe BSP
fallback that walks arbitrary userspace PTEs has been removed. Imported
user pages use long-term pins and are dirtied on writable release.

Validation and board tests
--------------------------

Source checks cover the ARM64 Image, all configured modules, DTBs and
Debian package generation. Both board DTBs and 90 overlay applications or
combinations were checked for successful merging and reciprocal media /
display graph endpoints. Selected mainline DT bindings were checked; the
complete vendor camera/media binding set has not been converted to YAML.
BSP wireless sources still emit existing prototype warnings.

The initial port was validated without a board. On 2026-11-18, an RK3576
board running Ubuntu Resolute GNOME completed the multimedia quick matrix
with 30-second playback samples: 25 PASS, 6 WARN and no FAIL. This covered
Panfrost, MPP H.264/HEVC/VP9 decoding, H.264/HEVC encoding with software
decode verification, mpv, GStreamer RGA scaling and Chromium. GStreamer
H.264 scaling rendered about 58 fps and retained a performance warning;
Vulkan, OpenCL and Chromium GPU sandbox warnings were also retained.
This is not full codec/model, suspend or peripheral coverage. Other board
validation should cover the items below. A subsequent 4K60 H.264 playback
test with GPU rendering, RGA scaling and pointer motion froze the board.
No previous-boot kernel log or serial backtrace was recovered. The earlier
quick-matrix result does not establish playback stability on this port.
The global IOMMU mapping/TLB performance changes used for that matrix have
been withdrawn pending isolation of the failure; playback performance must
be measured again with the restored mapping path.

* Serial boot, RK806 voltages, CPU frequency, thermal zones and fan.
* SD/eMMC/UFS reads and writes, PCIe/NVMe and USB2/USB3 devices.
* Wi-Fi connection and sustained transfer, Bluetooth scan and connection.
* HDMI/DP mode setting and sound; USB-C insertion, removal and both cable
  orientations; optional DSI display and touch.
* Panfrost rendering with Mesa and concurrent MPP H.264/HEVC decoding.
* MPP encoding/JPEG and RGA scaling, rotation and DMA-buf sharing. Exercise
  both RGA cores and concurrent JPEG/IEP/VDPP jobs to check shared MMUs.
* Each camera sensor on each port, RKAIQ streaming, then simultaneous
  dual-camera capture and display/encode.
* Rocket device enumeration and RK3576-compatible inference on both cores.
* Requested expansion overlays, followed by reboot and suspend/resume.

Keep the complete boot log and report the active overlays, DTB name,
userspace program versions and reproduction command for any failure.

Provenance and integration notes
--------------------------------

* Base: Linux 7.3.4, commit ``7595a62d4`` in this repository.
* BSP donor: local ``orange-pi-6.12-rk35xx`` commit ``98ce3d990``. Board
  wiring, DHD, ISP39/CIF, panel, CAN and selected MPP/RGA drivers come from
  that tree. Copyright notices and existing driver layout are retained.
* NPU: Jiaxing Hu's RK3576 Rocket v16 series, patches 1--15, from
  https://github.com/gahingwoo/linux-rk3576-npu at commit
  ``f240ed33a78b8739b5a06ed8e0ac5e813507b032``. Board integration uses
  594 MHz and a fixed 750 mV NPU supply; BSP RKNN and DMC DVFS are not used.
* PWM: Nicolas Frattaroli's multifunction PWM v5 submission, plus the
  applicable RK3576 VOP fixes, from Armbian's patch tree at commit
  ``38ca02432f4c5c30866858748efd1a4d9c3d7dce``.
* USB-C/DP: Sebastian Reichel's DW-DP v12, USBDP cleanup v15 parts 1/2,
  DWC3 Rockchip glue v19 and USBDP part 3 v17 submissions. Cover messages
  identify the exact series:

  - ``20261114-synopsys-dw-dp-improvements-v12-0-d42d3dc5bdd4@collabora.com``
  - ``20260915-rockchip-usbdp-cleanup-v15-0-80e2c11d1ce8@collabora.com``
  - ``20260915-rockchip-usbdp-cleanup-part2-v15-0-8d507cb1174f@collabora.com``
  - ``20261114-b4-rockchip-dwc3-rockchip-glue-v19-0-b79fb5f4b42a@collabora.com``
  - ``20261114-b4-rockchip-usbdp-cleanup-part3-v17-0-1af5f566408e@collabora.com``

The mainline Rockchip IOMMU driver remains in use. Shared masters are
placed in one IOMMU group per hardware provider. The two RK3576 encoder
cores sharing a CCU also share a group: their task lists contain DMA
addresses allocated through the main core, which the CCU can schedule on
either core. Grouping happens before DMA setup, without replacing an
active default domain.

Page mapping, unmapping and TLB invalidation retain the Linux 7.3 base
implementation. RGA performance work must not change these common paths
for unrelated IOMMU clients.

DMA-API domains retain their own cookie and address allocator; BSP fault
recovery callbacks are kept on the Rockchip hardware instance instead.
No vendor IOMMU driver, private DMA cookie layout or vendor DMA-heap
subsystem is substituted.
