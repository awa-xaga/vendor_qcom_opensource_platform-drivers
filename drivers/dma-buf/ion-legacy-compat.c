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

#define ION_NUM_HEAP_IDS	32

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
	{ 19, "ion-qseecom-ta",     ION_HEAP_TYPE_DMA,           false, "qcom,qseecom-ta", NULL },
	{ 22, "ion-adsp",           ION_HEAP_TYPE_DMA,           false, "qcom,adsp", NULL },
	{ 25, "ion-system",         0,                           false, "system",
	  "qcom,system-uncached" },
	{ 27, "ion-qseecom",        ION_HEAP_TYPE_DMA,           false, "qcom,qseecom", NULL },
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

struct ion_compat {
	struct miscdevice misc;
	struct dma_heap *heap[ION_HEAP_COUNT][2];
	struct dma_heap *secure[ION_SECURE_HEAP_COUNT];
};

static struct ion_compat *ion;

/* Resolve a dma-heap once and keep the reference until module removal. */
static struct dma_heap *ion_resolve(struct dma_heap **slot, const char *name)
{
	if (*slot)
		return *slot;
	if (!name)
		return NULL;
	*slot = dma_heap_find(name);
	return *slot;
}

static const struct ion_heap_desc *ion_heap_desc(u32 id)
{
	unsigned int i;

	for (i = 0; i < ION_HEAP_COUNT; i++)
		if (ion_heaps[i].id == id)
			return &ion_heaps[i];
	return NULL;
}

static struct dma_heap *ion_secure_heap(struct ion_compat *ion, u32 flags)
{
	u32 cp = flags & ION_FLAGS_CP_MASK;
	unsigned int i;

	if (!cp || !is_power_of_2(cp))
		return NULL;

	for (i = 0; i < ION_SECURE_HEAP_COUNT; i++)
		if (ion_secure_heaps[i].flag == cp)
			return ion_resolve(&ion->secure[i],
					   ion_secure_heaps[i].name);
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

static struct dma_heap *ion_get_heap(struct ion_compat *ion,
				     const struct ion_heap_desc *desc,
				     u32 flags)
{
	if (desc->secure)
		return ion_secure_heap(ion, flags);

	return ion_resolve(&ion->heap[desc - ion_heaps][0],
			   desc->dma_heap);
}

static bool ion_heap_present(struct ion_compat *ion, unsigned int idx)
{
	const struct ion_heap_desc *desc = &ion_heaps[idx];
	unsigned int i;

	if (desc->secure) {
		for (i = 0; i < ION_SECURE_HEAP_COUNT; i++)
			if (ion_resolve(&ion->secure[i],
					ion_secure_heaps[i].name))
				return true;
		return false;
	}

	if (ion_resolve(&ion->heap[idx][0], desc->dma_heap))
		return true;
	if (desc->dma_heap_uncached &&
	    ion_resolve(&ion->heap[idx][1], desc->dma_heap_uncached))
		return true;
	return false;
}

static int ion_alloc(struct ion_compat *ion, void __user *arg)
{
	struct ion_allocation_data data;
	const struct ion_heap_desc *desc;
	struct dma_heap *heap;
	struct dma_buf *buffer;
	u32 id, mask;
	int fd;

	if (copy_from_user(&data, arg, sizeof(data)))
		return -EFAULT;

	if (!data.len || data.unused)
		return -EINVAL;

	/*
	 * The vendor ABI passes a mask so that a client can express a
	 * preference set.  All legacy-compat clients use a single bit; accept
	 * that and refuse ambiguous masks rather than silently picking a heap.
	 */
	mask = data.heap_id_mask & (BIT(ION_NUM_HEAP_IDS) - 1);
	if (!mask || !is_power_of_2(mask))
		return -EINVAL;
	id = __ffs(mask);

	desc = ion_heap_desc(id);
	if (!desc || !ion_flags_valid(data.flags, desc->secure))
		return -EOPNOTSUPP;

	/*
	 * A cached/uncached choice only exists for the non-secure system heap:
	 * the secure heaps are always the uncached QCOM secure system heap.
	 */
	if (!desc->secure) {
		bool uncached = !(data.flags & (ION_FLAG_CACHED |
						ION_FLAG_CACHED_NEEDS_SYNC));

		/*
		 * Only the general system heap has a cached and an uncached
		 * instance.  The qseecom/TA/ADSP heaps are DMA heaps, which
		 * are coherent and have no cached variant: a client that
		 * omits ION_FLAG_CACHED must not be refused there.
		 */
		if (uncached && desc->dma_heap_uncached)
			heap = ion_resolve(&ion->heap[desc - ion_heaps][1],
					   desc->dma_heap_uncached);
		else
			heap = ion_get_heap(ion, desc, data.flags);
	} else {
		heap = ion_get_heap(ion, desc, data.flags);
	}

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
		if (ion_heap_present(ion, i))
			count++;
	}

	if (query.cnt && query.heaps) {
		u32 reported = 0;

		heaps = kcalloc(query.cnt, sizeof(*heaps), GFP_KERNEL);
		if (!heaps)
			return -ENOMEM;

		for (i = 0; i < ION_HEAP_COUNT && reported < query.cnt; i++) {
			if (!ion_heap_present(ion, i))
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
	unsigned int i;
	int ret;

	compat = devm_kzalloc(&pdev->dev, sizeof(*compat), GFP_KERNEL);
	if (!compat)
		return -ENOMEM;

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

	/*
	 * Do not resolve anything here: qcom_dma_heaps.ko is an independent
	 * vendor module and may probe after this one.  Resolution happens on
	 * the first allocation and in ION_IOC_HEAP_QUERY, which reports the
	 * heaps that really exist rather than what the board asked for.
	 */
	for (i = 0; i < ION_HEAP_COUNT; i++)
		dev_info(&pdev->dev, "legacy heap %u (%s) -> %s\n",
			 ion_heaps[i].id, ion_heaps[i].name,
			 ion_heaps[i].secure ? "ION_FLAG_CP_* secure heap" :
			 ion_heaps[i].dma_heap);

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
	for (i = 0; i < ION_SECURE_HEAP_COUNT; i++)
		if (compat->secure[i])
			dma_heap_put(compat->secure[i]);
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
