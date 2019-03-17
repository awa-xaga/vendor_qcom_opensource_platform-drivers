/* SPDX-License-Identifier: GPL-2.0-only */
/* SDM845 4.19 ION kernel API backed by the DMA-BUF heap compatibility layer. */
#ifndef _ION_KERNEL_H
#define _ION_KERNEL_H

#include <linux/dma-buf.h>
#include <linux/bitmap.h>
#include <linux/ion.h>
#include <linux/msm_ion.h>

struct dma_buf *ion_alloc(size_t len, unsigned int heap_id_mask,
			  unsigned int flags);

static inline unsigned int ion_get_flags_num_vm_elems(unsigned int flags)
{
	unsigned long vm_flags = flags & ION_FLAGS_CP_MASK;

	return bitmap_weight(&vm_flags, BITS_PER_LONG);
}

#endif /* _ION_KERNEL_H */
