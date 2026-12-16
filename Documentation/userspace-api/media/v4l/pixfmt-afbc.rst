.. SPDX-License-Identifier: GFDL-1.1-no-invariants-or-later

.. _V4L2-PIX-FMT-AFBC-YUV420-16x16-10-SPLIT:

V4L2_PIX_FMT_AFBC_YUV420_16x16_10_SPLIT ('A16a')
================================================

This experimental format follows the Linux media AFBC RFC v2. A single
memory plane stores a 10-bit YUV 4:2:0 image in 16 by 16 superblocks.
The header uses 16 bytes per superblock and is rounded up to 1024 bytes.
Each superblock has a 512-byte sparse payload slot. The payload is split.
Use the dimensions returned by the CAPTURE queue for the block grid.
Use the COMPOSE selection rectangle for the visible pixels.

The corresponding DRM format is ``DRM_FORMAT_YUV420_10BIT`` with the ARM
AFBC modifier bits ``AFBC_FORMAT_MOD_BLOCK_SIZE_16x16``,
``AFBC_FORMAT_MOD_SPARSE`` and ``AFBC_FORMAT_MOD_SPLIT``.
The nominal bytesperline is the width rounded up to 16 pixels times 15/8.
There is no linear row layout. Allocate at least the returned sizeimage,
which may include extra hardware padding. Applications needing CPU-readable
pixel rows should negotiate a linear format instead.
