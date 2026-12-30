DE352 TFBD scanout experiment
=============================

This is a manual hardware test on the Orange Pi 4 Pro, outside the
normal kernel build. Do not install the module in a boot image. It
requires an isolated VT and a cooperating DRM master. Loading an
external module sets the out-of-tree kernel taint until the next boot.

Build against the exact configured, built tree of the target board::

  make -C "$KERNEL" M="$KERNEL/tools/testing/selftests/drivers/gpu/sun4i-tfbd" modules

Set ARCH and CROSS_COMPILE as for the target kernel when cross-building.
Use the companion tests/tfbd directory in the A733 Mesa repository.
The harness waits for Vulkan completion before passing the DMA-BUF
to the test master. The ioctl is private to the two test programs.
There is no new DRM modifier or regular plane property.

The test master sets a single linear AB24 or AB30 primary FB on
CRTC 0, 3840x2160 HDMI, no cursor or other overlays. With modesetting
locked, the module temporarily redirects VCH0 through TFBD using
the display register command queue. The compressed surface must use
a contiguous display IOVA and a 4096-byte aligned payload after the
metadata. A 256-byte aligned metadata offset bridges the difference
in alignment between the producer and DE352.

Use only known input images from the matching test driver. The ioctl
checks bounds and ownership but cannot identify a block layout from a
DMA-BUF. An incorrect layout can display corruption. The readback is
RGB8 before HDMI and limited to 2048 columns per capture. The harness
captures each half of the compressed image separately. Hold times
exclude the writeback transfer. The primary layer is restored after
each probe. On a DMA idle timeout, stop testing and reboot the test
target before retrying. Live DMA buffers are deliberately retained
because the engine could still access the memory.
