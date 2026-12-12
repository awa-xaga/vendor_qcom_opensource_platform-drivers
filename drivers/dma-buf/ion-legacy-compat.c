// SPDX-License-Identifier: GPL-2.0-only
/*
 * Legacy SDM845 ION userspace ABI on top of DMA-BUF heaps.
 *
 * The fd-based ALLOC and HEAP_QUERY have the same layout for both ABIs.
 *
 * This driver is a compatibility front-end, not an allocator: every
 * allocation is a real DMA-BUF heap allocation and the returned fd is the
 * dma-buf fd.
 *
 * The 4.19 ABI selects the content-protection endpoint at allocation time
 * with ION_FLAG_CP_* while the DMA-BUF heap model encodes it in the heap
 * name.  Each legacy flag is therefore translated to the heap that the QCOM
 * DMA-BUF heap driver creates for that VMID.  If the heap for a requested
 * VMID does not exist the allocation fails with -EOPNOTSUPP instead of
 * silently handing out HLOS-accessible memory.
 *
 * Heaps are resolved on first use rather than at probe: qcom_dma_heaps.ko and
 * this module are both vendor modules and their init order is not fixed.
 */

#include <linux/bits.h>
#include <linux/compat.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <linux/fs.h>
#include <linux/log2.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

/* UAPI from the SDM845 4.19 kernel (uapi/linux/ion.h + msm_ion.h). */
#define ION_FLAG_CACHED			BIT(0)
#define ION_FLAG_CACHED_NEEDS_SYNC	BIT(1)
#define ION_FLAG_POOL_FORCE_ALLOC	BIT(16)
#define ION_FLAG_CP_TOUCH		BIT(17)
#define ION_FLAG_CP_BITSTREAM		BIT(18)
#define ION_FLAG_CP_PIXEL		BIT(19)
#define ION_FLAG_CP_NON_PIXEL		BIT(20)
#define ION_FLAG_CP_CAMERA		BIT(21)
#define ION_FLAG_CP_HLOS		BIT(22)
#define ION_FLAG_CP_SPSS_SP		BIT(23)
#define ION_FLAG_CP_SPSS_SP_SHARED	BIT(24)
#define ION_FLAG_CP_SEC_DISPLAY		BIT(25)
#define ION_FLAG_CP_APP			BIT(26)
#define ION_FLAG_CP_CAMERA_PREVIEW	BIT(27)
#define ION_FLAG_ALLOW_NON_CONTIG	BIT(28)
#define ION_FLAG_CP_CDSP		BIT(29)
#define ION_FLAG_CP_SPSS_HLOS_SHARED	BIT(30)
#define ION_FLAGS_CP_MASK		0x6FFE0000U
#define ION_FLAG_SECURE			BIT(31)

#define ION_HEAP_TYPE_DMA		4
#define ION_HEAP_TYPE_SYSTEM_SECURE	7
#define ION_HEAP_TYPE_HYP_CMA		8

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

#define ION_QSEECOM_TA_HEAP_ID	19
#define ION_QSEECOM_HEAP_ID	27

/*
 * Legacy SDM845 heap IDs, names and types from the 4.19 sdm845-ion.dtsi and
 * msm_ion.h.  Secure heaps are selected by ION_FLAG_CP_*; the remaining ones
 * name the non-secure DMA-BUF heap that backs them.
 */
static const struct ion_heap_desc {
	u32 id;
	const char *name;
	u32 type;
	bool secure;
	const char *dma_heap;
	const char *dma_heap_uncached;
} ion_heaps[] = {
	{ 9,  "ion-system-secure",  ION_HEAP_TYPE_SYSTEM_SECURE, true,  NULL, NULL },
	{ 10, "ion-secure-display", ION_HEAP_TYPE_HYP_CMA,       true,  NULL, NULL },
	{ 13, "ion-spss",           ION_HEAP_TYPE_HYP_CMA,       true,  NULL, NULL },
	{ ION_QSEECOM_TA_HEAP_ID, "ion-qseecom-ta", ION_HEAP_TYPE_DMA, false, "qcom,qseecom-ta", NULL },
	{ 22, "ion-adsp",           ION_HEAP_TYPE_DMA,           false, "qcom,adsp", NULL },
	{ 25, "ion-system",         0,                           false, "system",
	  "qcom,system-uncached" },
	{ ION_QSEECOM_HEAP_ID, "ion-qseecom", ION_HEAP_TYPE_DMA, false, "qcom,qseecom", NULL },
};

#define ION_HEAP_COUNT ARRAY_SIZE(ion_heaps)

/* Legacy ION_FLAG_CP_* to the secure DMA-BUF heap for that VMID. */
static const struct ion_secure_heap {
	u32 flag;
	const char *name;
} ion_secure_heaps[] = {
	{ ION_FLAG_CP_TOUCH,		"qcom,secure-touch" },
	{ ION_FLAG_CP_BITSTREAM,	"qcom,secure-bitstream" },
	{ ION_FLAG_CP_PIXEL,		"qcom,secure-pixel" },
	{ ION_FLAG_CP_NON_PIXEL,	"qcom,secure-non-pixel" },
	{ ION_FLAG_CP_CAMERA,		"qcom,secure-camera" },
	{ ION_FLAG_CP_SEC_DISPLAY,	"qcom,secure-display" },
	{ ION_FLAG_CP_APP,		"qcom,secure-app" },
	{ ION_FLAG_CP_CAMERA_PREVIEW,	"qcom,secure-camera-preview" },
	{ ION_FLAG_CP_SPSS_SP,		"qcom,secure-spss" },
	{ ION_FLAG_CP_SPSS_SP_SHARED,	"qcom,secure-spss-shared" },
	{ ION_FLAG_CP_SPSS_HLOS_SHARED,	"qcom,secure-spss-hlos-shared" },
	{ ION_FLAG_CP_CDSP,		"qcom,secure-cdsp" },
};

#define ION_SECURE_HEAP_COUNT ARRAY_SIZE(ion_secure_heaps)

static const struct ion_heap_desc *ion_heap_desc(u32 id)
{
	unsigned int i;

	for (i = 0; i < ION_HEAP_COUNT; i++)
		if (ion_heaps[i].id == id)
			return &ion_heaps[i];
	return NULL;
}

static const char *ion_secure_heap_name(u32 flags)
{
	u32 cp = flags & ION_FLAGS_CP_MASK;
	unsigned int i;

	if (!cp || !is_power_of_2(cp))
		return NULL;

	for (i = 0; i < ION_SECURE_HEAP_COUNT; i++)
		if (ion_secure_heaps[i].flag == cp)
			return ion_secure_heaps[i].name;
	return NULL;
}

static bool ion_flags_valid(u32 flags, bool secure)
{
	u32 allowed = ION_FLAG_CACHED | ION_FLAG_CACHED_NEEDS_SYNC |
		      ION_FLAG_POOL_FORCE_ALLOC;

	if (secure)
		allowed |= ION_FLAGS_CP_MASK | ION_FLAG_ALLOW_NON_CONTIG |
			   ION_FLAG_SECURE;

	return !(flags & ~allowed);
}

static bool ion_heap_available(const char *name)
{
	struct dma_heap *heap = name ? dma_heap_find(name) : NULL;

	if (!heap)
		return false;
	dma_heap_put(heap);
	return true;
}

static bool ion_heap_present(const struct ion_heap_desc *desc)
{
	unsigned int i;

	if (desc->secure) {
		for (i = 0; i < ION_SECURE_HEAP_COUNT; i++)
			if (ion_heap_available(ion_secure_heaps[i].name))
				return true;
		return false;
	}

	return ion_heap_available(desc->dma_heap) ||
	       ion_heap_available(desc->dma_heap_uncached);
}

static struct dma_buf *ion_alloc_buffer(u64 len, u32 mask, u32 flags)
{
	const struct ion_heap_desc *desc;
	struct dma_heap *heap;
	struct dma_buf *buffer;
	const char *name;

	/* Reject ambiguous masks and lengths that would wrap during PAGE_ALIGN. */
	if (!len || len > SIZE_MAX - (PAGE_SIZE - 1) || !is_power_of_2(mask))
		return ERR_PTR(-EINVAL);
	desc = ion_heap_desc(__ffs(mask));
	if (!desc || !ion_flags_valid(flags, desc->secure))
		return ERR_PTR(-EOPNOTSUPP);

	/*
	 * A cached/uncached choice only exists for the non-secure system heap:
	 * the secure heaps are always the uncached QCOM secure system heap.
	 */
	if (desc->secure)
		name = ion_secure_heap_name(flags);
	else if (desc->dma_heap_uncached &&
		 !(flags & (ION_FLAG_CACHED | ION_FLAG_CACHED_NEEDS_SYNC)))
		name = desc->dma_heap_uncached;
	else
		name = desc->dma_heap;

	heap = name ? dma_heap_find(name) : NULL;
	if (!heap)
		return ERR_PTR(-EOPNOTSUPP);
	buffer = dma_heap_buffer_alloc(heap, len, O_RDWR | O_CLOEXEC, 0);
	dma_heap_put(heap);
	return buffer;
}

static inline int ion_legacy_validate(u64 align, u32 mask, u32 flags)
{
	/* The stock QSEECOM client uses page alignment and uncached buffers. */
	if (flags || (mask != BIT(ION_QSEECOM_TA_HEAP_ID) &&
		      mask != BIT(ION_QSEECOM_HEAP_ID)))
		return -EOPNOTSUPP;
	if (align > PAGE_SIZE || (align && !is_power_of_2(align)))
		return -EINVAL;
	return 0;
}

static int ion_alloc(void __user *arg)
{
	struct ion_allocation_data data;
	struct dma_buf *buffer;
	int fd;

	if (copy_from_user(&data, arg, sizeof(data)))
		return -EFAULT;
	if (data.unused)
		return -EINVAL;
	buffer = ion_alloc_buffer(data.len, data.heap_id_mask, data.flags);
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

static int ion_heap_query(void __user *arg)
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
		if (ion_heap_present(&ion_heaps[i]))
			count++;
	}

	if (query.cnt && query.heaps) {
		u32 reported = 0;

		heaps = kcalloc(query.cnt, sizeof(*heaps), GFP_KERNEL);
		if (!heaps)
			return -ENOMEM;

		for (i = 0; i < ION_HEAP_COUNT && reported < query.cnt; i++) {
			if (!ion_heap_present(&ion_heaps[i]))
				continue;
			strscpy(heaps[reported].name, ion_heaps[i].name,
				sizeof(heaps[reported].name));
			heaps[reported].type = ion_heaps[i].type;
			heaps[reported].heap_id = ion_heaps[i].id;
			reported++;
		}

		if (copy_to_user(u64_to_user_ptr(query.heaps), heaps,
				 reported * sizeof(*heaps))) {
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
	void __user *argp = (void __user *)arg;

	switch (cmd) {
	case ION_IOC_ALLOC:
		return ion_alloc(argp);
	case ION_IOC_HEAP_QUERY:
		return ion_heap_query(argp);
	default:
		return -ENOTTY;
	}
}

static const struct file_operations ion_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= ion_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl	= compat_ptr_ioctl,
#endif
	.llseek		= no_llseek,
};

static int ion_compat_probe(struct platform_device *pdev)
{
	struct miscdevice *misc;
	int ret;

	misc = devm_kzalloc(&pdev->dev, sizeof(*misc), GFP_KERNEL);
	if (!misc)
		return -ENOMEM;

	misc->minor = MISC_DYNAMIC_MINOR;
	misc->name = "ion";
	misc->fops = &ion_fops;
	misc->parent = &pdev->dev;
	misc->mode = 0666;

	ret = misc_register(misc);
	if (ret)
		return ret;

	platform_set_drvdata(pdev, misc);
	dev_info(&pdev->dev, "legacy ION ABI registered on /dev/ion\n");
	return 0;
}

static int ion_compat_remove(struct platform_device *pdev)
{
	misc_deregister(platform_get_drvdata(pdev));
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
