// SPDX-License-Identifier: GPL-2.0-only
/*
 * Legacy SDM845 ION userspace ABI on top of DMA-BUF heaps.
 *
 * The SDM845 4.19 vendor userspace opens /dev/ion and uses exactly two
 * ioctls: ION_IOC_ALLOC (an fd is returned in ion_allocation_data.fd) and
 * ION_IOC_HEAP_QUERY.  Both structures use fixed-width fields, so the 32-bit
 * and 64-bit layouts are identical; compat_ioctl points at the same handler.
 *
 * This driver is a compatibility front-end, not an allocator: every
 * allocation is a real DMA-BUF heap allocation and the returned fd is the
 * dma-buf fd.  Protected/secure heaps are only advertised when the
 * corresponding secure DMA-BUF heap exists; otherwise allocation fails with
 * -EOPNOTSUPP instead of returning ordinary memory.
 */

#include <linux/compat.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

/* UAPI from the SDM845 4.19 kernel (include/uapi/linux/ion.h). */
#define ION_FLAG_CACHED			BIT(0)
#define ION_FLAG_CACHED_NEEDS_SYNC	BIT(1)

struct ion_allocation_data {
	__u64 len;
	__u32 heap_id_mask;
	__u32 flags;
	__u32 fd;
	__u32 unused;
};

struct ion_heap_data {
	char name[32];
	__u32 type;
	__u32 heap_id;
	__u32 reserved0;
	__u32 reserved1;
	__u32 reserved2;
};

struct ion_heap_query {
	__u32 cnt;
	__u32 reserved0;
	__u64 heaps;
	__u32 reserved1;
	__u32 reserved2;
};

#define ION_IOC_MAGIC		'I'
#define ION_IOC_ALLOC		_IOWR(ION_IOC_MAGIC, 0, struct ion_allocation_data)
#define ION_IOC_HEAP_QUERY	_IOWR(ION_IOC_MAGIC, 8, struct ion_heap_query)

#define ION_NUM_HEAP_IDS	32

/*
 * Legacy SDM845 heap IDs and the DMA-BUF heap that implements them.
 * IDs, types and names come from the SDM845 4.19 sdm845-ion.dtsi and the
 * 4.19 userspace header.  The list is ordered by heap ID.
 */
static const struct ion_heap_desc {
	u32 id;
	const char *dma_heap;	/* primary dma-heap name */
	const char *dma_heap_uncached;
	const char *name;
	u32 type;
} ion_heaps[] = {
	{ 9,  "qcom,secure-pixel", NULL, "ion-system-secure", 0 },
	{ 19, "qcom,qseecom-ta", NULL, "ion-qseecom-ta", 3 },
	{ 22, "qcom,adsp", NULL, "ion-adsp", 3 },
	{ 25, "system", "qcom,system-uncached", "ion-system", 0 },
	{ 27, "qcom,qseecom", NULL, "ion-qseecom", 3 },
};

#define ION_HEAP_COUNT ARRAY_SIZE(ion_heaps)

struct ion_compat {
	struct miscdevice misc;
	struct dma_heap *heap[ION_HEAP_COUNT][2];
	bool present[ION_HEAP_COUNT];
};

static struct ion_compat *ion;

static struct dma_heap *ion_get_heap(struct ion_compat *ion, u32 id, u32 flags)
{
	unsigned int i;
	bool uncached = !(flags & (ION_FLAG_CACHED |
				    ION_FLAG_CACHED_NEEDS_SYNC));

	for (i = 0; i < ION_HEAP_COUNT; i++) {
		if (ion_heaps[i].id == id)
			return ion->heap[i][uncached];
	}
	return NULL;
}

static int ion_alloc(struct ion_compat *ion, void __user *arg)
{
	struct ion_allocation_data data;
	struct dma_heap *heap = NULL;
	struct dma_buf *buffer;
	u32 id, mask;
	int fd;

	if (copy_from_user(&data, arg, sizeof(data)))
		return -EFAULT;

	if (!data.len || data.unused)
		return -EINVAL;
	if (data.flags & ~(ION_FLAG_CACHED | ION_FLAG_CACHED_NEEDS_SYNC))
		return -EOPNOTSUPP;

	/*
	 * The vendor ABI passes a mask so that a client can express a
	 * preference set.  All legacy-compat clients use a single bit; accept
	 * that
	 * and refuse ambiguous masks rather than silently picking a heap.
	 */
	mask = data.heap_id_mask & (BIT(ION_NUM_HEAP_IDS) - 1);
	if (!mask || !is_power_of_2(mask))
		return -EINVAL;
	id = __ffs(mask);

	heap = ion_get_heap(ion, id, data.flags);
	if (!heap)
		return -EOPNOTSUPP;

	buffer = dma_heap_buffer_alloc(heap, data.len, O_RDWR | O_CLOEXEC, 0);
	if (IS_ERR(buffer))
		return PTR_ERR(buffer);

	fd = get_unused_fd_flags(O_CLOEXEC);
	if (fd < 0) {
		dma_buf_put(buffer);
		return fd;
	}

	data.fd = fd;
	if (copy_to_user(arg, &data, sizeof(data))) {
		put_unused_fd(fd);
		dma_buf_put(buffer);
		return -EFAULT;
	}

	fd_install(fd, buffer->file);
	return 0;
}

static int ion_heap_query(struct ion_compat *ion, void __user *arg)
{
	struct ion_heap_query query;
	struct ion_heap_data *heaps = NULL;
	u32 count = 0, i;

	if (copy_from_user(&query, arg, sizeof(query)))
		return -EFAULT;
	if (query.reserved0 || query.reserved1 || query.reserved2)
		return -EINVAL;
	if (query.cnt > ION_HEAP_COUNT)
		return -EINVAL;

	for (i = 0; i < ION_HEAP_COUNT; i++) {
		if (ion->present[i])
			count++;
	}

	if (query.cnt && query.heaps) {
		heaps = kcalloc(query.cnt, sizeof(*heaps), GFP_KERNEL);
		if (!heaps)
			return -ENOMEM;

		count = 0;
		for (i = 0; i < ION_HEAP_COUNT && count < query.cnt; i++) {
			if (!ion->present[i])
				continue;
			strscpy(heaps[count].name, ion_heaps[i].name,
				sizeof(heaps[count].name));
			heaps[count].type = ion_heaps[i].type;
			heaps[count].heap_id = ion_heaps[i].id;
			count++;
		}

		if (copy_to_user(u64_to_user_ptr(query.heaps), heaps,
				 count * sizeof(*heaps))) {
			kfree(heaps);
			return -EFAULT;
		}
		kfree(heaps);
	}

	query.cnt = count;
	if (copy_to_user(arg, &query, sizeof(query)))
		return -EFAULT;
	return 0;
}

static long ion_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct ion_compat *ion = file->private_data;
	void __user *argp = (void __user *)arg;

	switch (cmd) {
	case ION_IOC_ALLOC:
		return ion_alloc(ion, argp);
	case ION_IOC_HEAP_QUERY:
		return ion_heap_query(ion, argp);
	default:
		return -ENOTTY;
	}
}

static int ion_open(struct inode *inode, struct file *file)
{
	file->private_data = ion;
	return 0;
}

static const struct file_operations ion_fops = {
	.owner		= THIS_MODULE,
	.open		= ion_open,
	.unlocked_ioctl	= ion_ioctl,
	.compat_ioctl	= ion_ioctl,
	.llseek		= no_llseek,
};

static int ion_compat_probe(struct platform_device *pdev)
{
	struct ion_compat *compat;
	unsigned int i, j;
	int ret;

	compat = devm_kzalloc(&pdev->dev, sizeof(*compat), GFP_KERNEL);
	if (!compat)
		return -ENOMEM;

	for (i = 0; i < ION_HEAP_COUNT; i++) {
		const char *names[2] = { ion_heaps[i].dma_heap,
					 ion_heaps[i].dma_heap_uncached };

		for (j = 0; j < 2; j++) {
			if (!names[j])
				continue;
			compat->heap[i][j] = dma_heap_find(names[j]);
			if (compat->heap[i][j])
				compat->present[i] = true;
		}
		if (compat->present[i])
			dev_info(&pdev->dev, "heap %u (%s) -> %s\n",
				 ion_heaps[i].id, ion_heaps[i].name,
				 ion_heaps[i].dma_heap);
		else
			dev_warn(&pdev->dev,
				 "heap %u (%s) unavailable: no %s dma-heap\n",
				 ion_heaps[i].id, ion_heaps[i].name,
				 ion_heaps[i].dma_heap);
	}

	compat->misc.minor = MISC_DYNAMIC_MINOR;
	compat->misc.name = "ion";
	compat->misc.fops = &ion_fops;
	compat->misc.parent = &pdev->dev;
	compat->misc.mode = 0666;

	ret = misc_register(&compat->misc);
	if (ret)
		return ret;

	platform_set_drvdata(pdev, compat);
	ion = compat;
	dev_info(&pdev->dev, "legacy ION ABI registered on /dev/ion\n");
	return 0;
}

static int ion_compat_remove(struct platform_device *pdev)
{
	struct ion_compat *compat = platform_get_drvdata(pdev);
	unsigned int i, j;

	misc_deregister(&compat->misc);
	for (i = 0; i < ION_HEAP_COUNT; i++)
		for (j = 0; j < 2; j++)
			if (compat->heap[i][j])
				dma_heap_put(compat->heap[i][j]);
	ion = NULL;
	return 0;
}

static const struct of_device_id ion_compat_match[] = {
	{ .compatible = "qcom,msm-ion" },
	{ .compatible = "qcom,ion" },
	{ }
};
MODULE_DEVICE_TABLE(of, ion_compat_match);

static struct platform_driver ion_compat_driver = {
	.probe = ion_compat_probe,
	.remove = ion_compat_remove,
	.driver = {
		.name = "qcom-ion-compat",
		.of_match_table = ion_compat_match,
	},
};
module_platform_driver(ion_compat_driver);

MODULE_DESCRIPTION("Legacy SDM845 ION userspace ABI over DMA-BUF heaps");
MODULE_LICENSE("GPL v2");
