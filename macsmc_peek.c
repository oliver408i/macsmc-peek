#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/debugfs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/capability.h>
#include <linux/mutex.h>
#include <linux/fs.h>
#include <linux/device.h>
#include <linux/sysfs.h>
#include <linux/hwmon.h>
#include <linux/minmax.h>
#include <linux/limits.h>
#include <linux/unaligned.h>
#include <linux/errno.h>
#include <linux/types.h>
#include <linux/byteorder/generic.h>
#include <linux/err.h>
#include <linux/math64.h>

#include <linux/mfd/macsmc.h>

#define DRV_NAME  "macsmc-peek"
#define DBG_DIR   "macsmc_peek"
#define MAX_READ  32

struct macsmc_peek {
	struct apple_smc *smc;
	struct dentry *dbg_dir;
	struct dentry *dbg_req;
	struct dentry *dbg_resp;
	struct dentry *dbg_list;

	struct mutex lock;
	smc_key last_key;
	int last_err;
	struct apple_smc_key_info last_info;
	u8 last_buf[MAX_READ];
	u8 last_len;
	struct device *hwmon_dev;
};

enum macsmc_hwmon_sensor_kind {
	MACSMC_SENSOR_KIND_KEY,
	MACSMC_SENSOR_KIND_CPU_MAX,
	MACSMC_SENSOR_KIND_CPU_AVG,
};

enum macsmc_hwmon_value_kind {
	MACSMC_VALUE_TEMP,
	MACSMC_VALUE_POWER,
	MACSMC_VALUE_VOLTAGE,
	MACSMC_VALUE_CURRENT,
	MACSMC_VALUE_MAX,
};

struct macsmc_hwmon_sensor_desc {
	smc_key key;
	const char *label;
	enum macsmc_hwmon_sensor_kind kind;
	enum macsmc_hwmon_value_kind value_kind;
	bool cpu_hotspot;
};

enum macsmc_hwmon_attr_kind {
	MACSMC_ATTR_KIND_INPUT,
	MACSMC_ATTR_KIND_LABEL,
};

struct macsmc_hwmon_attr {
	struct device_attribute attr;
	unsigned int sensor_index;
	enum macsmc_hwmon_attr_kind kind;
};

static ssize_t macsmc_hwmon_show(struct device *dev,
				 struct device_attribute *attr,
				 char *buf);

#define MACSMC_KEY_TP02 __SMC_KEY('T', 'p', '0', '2')
#define MACSMC_KEY_TP0A __SMC_KEY('T', 'p', '0', 'A')
#define MACSMC_KEY_TP0g __SMC_KEY('T', 'p', '0', 'g')
#define MACSMC_KEY_TP0o __SMC_KEY('T', 'p', '0', 'o')
#define MACSMC_KEY_Tg0f __SMC_KEY('T', 'g', '0', 'f')
#define MACSMC_KEY_TB0T __SMC_KEY('T', 'B', '0', 'T')
#define MACSMC_KEY_PDTR __SMC_KEY('P', 'D', 'T', 'R')
#define MACSMC_KEY_PSTR __SMC_KEY('P', 'S', 'T', 'R')
#define MACSMC_KEY_PPBR __SMC_KEY('P', 'P', 'B', 'R')
#define MACSMC_KEY_PHPC __SMC_KEY('P', 'H', 'P', 'C')
#define MACSMC_KEY_PO3R __SMC_KEY('P', 'O', '3', 'R')
#define MACSMC_KEY_PO5R __SMC_KEY('P', 'O', '5', 'R')
#define MACSMC_KEY_PCMC __SMC_KEY('P', 'C', 'M', 'C')
#define MACSMC_KEY_VD0R __SMC_KEY('V', 'D', '0', 'R')
#define MACSMC_KEY_VP0R __SMC_KEY('V', 'P', '0', 'R')
#define MACSMC_KEY_ID0R __SMC_KEY('I', 'D', '0', 'R')
#define MACSMC_KEY_IO3R __SMC_KEY('I', 'O', '3', 'R')
#define MACSMC_KEY_IO5R __SMC_KEY('I', 'O', '5', 'R')
#define MACSMC_KEY_IPBR __SMC_KEY('I', 'P', 'B', 'R')
#define MACSMC_KEY_ICMC __SMC_KEY('I', 'C', 'M', 'C')

static const long macsmc_hwmon_value_scales[MACSMC_VALUE_MAX] = {
	[MACSMC_VALUE_TEMP] = 1000,
	[MACSMC_VALUE_POWER] = 1000000,
	[MACSMC_VALUE_VOLTAGE] = 1000,
	[MACSMC_VALUE_CURRENT] = 1000,
};

static const struct macsmc_hwmon_sensor_desc macsmc_hwmon_sensors[] = {
	{ .key = MACSMC_KEY_TP02, .label = "CPU hotspot Tp02", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_TEMP, .cpu_hotspot = true },
	{ .key = MACSMC_KEY_TP0A, .label = "CPU hotspot Tp0A", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_TEMP, .cpu_hotspot = true },
	{ .key = MACSMC_KEY_TP0g, .label = "CPU hotspot Tp0g", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_TEMP, .cpu_hotspot = true },
	{ .key = MACSMC_KEY_TP0o, .label = "CPU hotspot Tp0o", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_TEMP, .cpu_hotspot = true },
	{ .key = MACSMC_KEY_Tg0f, .label = "GPU temp Tg0f", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_TEMP },
	{ .key = MACSMC_KEY_TB0T, .label = "Battery temp TB0T", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_TEMP },
	{ .label = "CPU hotspot max", .kind = MACSMC_SENSOR_KIND_CPU_MAX, .value_kind = MACSMC_VALUE_TEMP },
	{ .label = "CPU hotspot average", .kind = MACSMC_SENSOR_KIND_CPU_AVG, .value_kind = MACSMC_VALUE_TEMP },
	{ .key = MACSMC_KEY_PDTR, .label = "DC-in total power PDTR", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_POWER },
	{ .key = MACSMC_KEY_PSTR, .label = "System total power PSTR", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_POWER },
	{ .key = MACSMC_KEY_PPBR, .label = "Battery discharge power PPBR", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_POWER },
	{ .key = MACSMC_KEY_PHPC, .label = "Heatpipe power PHPC", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_POWER },
	{ .key = MACSMC_KEY_PO3R, .label = "3.3V rail power PO3R", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_POWER },
	{ .key = MACSMC_KEY_PO5R, .label = "5V rail power PO5R", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_POWER },
	{ .key = MACSMC_KEY_PCMC, .label = "Camera power PCMC", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_POWER },
	{ .key = MACSMC_KEY_VD0R, .label = "DC-in voltage VD0R", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_VOLTAGE },
	{ .key = MACSMC_KEY_VP0R, .label = "PBus rail voltage VP0R", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_VOLTAGE },
	{ .key = MACSMC_KEY_ID0R, .label = "DC-in current ID0R", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_CURRENT },
	{ .key = MACSMC_KEY_IO3R, .label = "3.3V rail current IO3R", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_CURRENT },
	{ .key = MACSMC_KEY_IO5R, .label = "Battery BMON current IO5R", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_CURRENT },
	{ .key = MACSMC_KEY_IPBR, .label = "Battery BMON current IPBR", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_CURRENT },
	{ .key = MACSMC_KEY_ICMC, .label = "Camera current ICMC", .kind = MACSMC_SENSOR_KIND_KEY, .value_kind = MACSMC_VALUE_CURRENT },
};

#define MACSMC_HWMON_SENSOR_COUNT ARRAY_SIZE(macsmc_hwmon_sensors)

#define MACSMC_ATTR_INPUT(_idx, _name) \
	{ \
		.attr = __ATTR(_name, 0444, macsmc_hwmon_show, NULL), \
		.sensor_index = (_idx), \
		.kind = MACSMC_ATTR_KIND_INPUT, \
	}

#define MACSMC_ATTR_LABEL(_idx, _name) \
	{ \
		.attr = __ATTR(_name, 0444, macsmc_hwmon_show, NULL), \
		.sensor_index = (_idx), \
		.kind = MACSMC_ATTR_KIND_LABEL, \
	}

static struct macsmc_hwmon_attr macsmc_hwmon_attrs[] = {
	MACSMC_ATTR_INPUT(0, temp1_input),
	MACSMC_ATTR_LABEL(0, temp1_label),
	MACSMC_ATTR_INPUT(1, temp2_input),
	MACSMC_ATTR_LABEL(1, temp2_label),
	MACSMC_ATTR_INPUT(2, temp3_input),
	MACSMC_ATTR_LABEL(2, temp3_label),
	MACSMC_ATTR_INPUT(3, temp4_input),
	MACSMC_ATTR_LABEL(3, temp4_label),
	MACSMC_ATTR_INPUT(4, temp5_input),
	MACSMC_ATTR_LABEL(4, temp5_label),
	MACSMC_ATTR_INPUT(5, temp6_input),
	MACSMC_ATTR_LABEL(5, temp6_label),
	MACSMC_ATTR_INPUT(6, temp7_input),
	MACSMC_ATTR_LABEL(6, temp7_label),
	MACSMC_ATTR_INPUT(7, temp8_input),
	MACSMC_ATTR_LABEL(7, temp8_label),
	MACSMC_ATTR_INPUT(8, power1_input),
	MACSMC_ATTR_LABEL(8, power1_label),
	MACSMC_ATTR_INPUT(9, power2_input),
	MACSMC_ATTR_LABEL(9, power2_label),
	MACSMC_ATTR_INPUT(10, power3_input),
	MACSMC_ATTR_LABEL(10, power3_label),
	MACSMC_ATTR_INPUT(11, power4_input),
	MACSMC_ATTR_LABEL(11, power4_label),
	MACSMC_ATTR_INPUT(12, power5_input),
	MACSMC_ATTR_LABEL(12, power5_label),
	MACSMC_ATTR_INPUT(13, power6_input),
	MACSMC_ATTR_LABEL(13, power6_label),
	MACSMC_ATTR_INPUT(14, power7_input),
	MACSMC_ATTR_LABEL(14, power7_label),
	MACSMC_ATTR_INPUT(15, in1_input),
	MACSMC_ATTR_LABEL(15, in1_label),
	MACSMC_ATTR_INPUT(16, in2_input),
	MACSMC_ATTR_LABEL(16, in2_label),
	MACSMC_ATTR_INPUT(17, curr1_input),
	MACSMC_ATTR_LABEL(17, curr1_label),
	MACSMC_ATTR_INPUT(18, curr2_input),
	MACSMC_ATTR_LABEL(18, curr2_label),
	MACSMC_ATTR_INPUT(19, curr3_input),
	MACSMC_ATTR_LABEL(19, curr3_label),
	MACSMC_ATTR_INPUT(20, curr4_input),
	MACSMC_ATTR_LABEL(20, curr4_label),
	MACSMC_ATTR_INPUT(21, curr5_input),
	MACSMC_ATTR_LABEL(21, curr5_label),
};

static struct attribute *macsmc_hwmon_attr_ptrs[] = {
	&macsmc_hwmon_attrs[0].attr.attr,
	&macsmc_hwmon_attrs[1].attr.attr,
	&macsmc_hwmon_attrs[2].attr.attr,
	&macsmc_hwmon_attrs[3].attr.attr,
	&macsmc_hwmon_attrs[4].attr.attr,
	&macsmc_hwmon_attrs[5].attr.attr,
	&macsmc_hwmon_attrs[6].attr.attr,
	&macsmc_hwmon_attrs[7].attr.attr,
	&macsmc_hwmon_attrs[8].attr.attr,
	&macsmc_hwmon_attrs[9].attr.attr,
	&macsmc_hwmon_attrs[10].attr.attr,
	&macsmc_hwmon_attrs[11].attr.attr,
	&macsmc_hwmon_attrs[12].attr.attr,
	&macsmc_hwmon_attrs[13].attr.attr,
	&macsmc_hwmon_attrs[14].attr.attr,
	&macsmc_hwmon_attrs[15].attr.attr,
	&macsmc_hwmon_attrs[16].attr.attr,
	&macsmc_hwmon_attrs[17].attr.attr,
	&macsmc_hwmon_attrs[18].attr.attr,
	&macsmc_hwmon_attrs[19].attr.attr,
	&macsmc_hwmon_attrs[20].attr.attr,
	&macsmc_hwmon_attrs[21].attr.attr,
	&macsmc_hwmon_attrs[22].attr.attr,
	&macsmc_hwmon_attrs[23].attr.attr,
	&macsmc_hwmon_attrs[24].attr.attr,
	&macsmc_hwmon_attrs[25].attr.attr,
	&macsmc_hwmon_attrs[26].attr.attr,
	&macsmc_hwmon_attrs[27].attr.attr,
	&macsmc_hwmon_attrs[28].attr.attr,
	&macsmc_hwmon_attrs[29].attr.attr,
	&macsmc_hwmon_attrs[30].attr.attr,
	&macsmc_hwmon_attrs[31].attr.attr,
	&macsmc_hwmon_attrs[32].attr.attr,
	&macsmc_hwmon_attrs[33].attr.attr,
	&macsmc_hwmon_attrs[34].attr.attr,
	&macsmc_hwmon_attrs[35].attr.attr,
	&macsmc_hwmon_attrs[36].attr.attr,
	&macsmc_hwmon_attrs[37].attr.attr,
	&macsmc_hwmon_attrs[38].attr.attr,
	&macsmc_hwmon_attrs[39].attr.attr,
	&macsmc_hwmon_attrs[40].attr.attr,
	&macsmc_hwmon_attrs[41].attr.attr,
	&macsmc_hwmon_attrs[42].attr.attr,
	&macsmc_hwmon_attrs[43].attr.attr,
	NULL,
};

static const struct attribute_group macsmc_hwmon_group = {
	.attrs = macsmc_hwmon_attr_ptrs,
};

static const struct attribute_group *macsmc_hwmon_groups[] = {
	&macsmc_hwmon_group,
	NULL,
};

/* ---- no-DT fallback plumbing ---- */

static char *smc_parent_name = "23e400000.smc";
module_param(smc_parent_name, charp, 0444);
MODULE_PARM_DESC(smc_parent_name, "Platform device name of the Apple SMC (default: 23e400000.smc)");

static struct platform_device *peek_pdev;
static struct device *smc_parent_dev;

/* ---- helpers ---- */

static inline bool fourcc_char_ok(char c)
{
	/* printable ASCII excluding whitespace */
	return (c >= 0x21 && c <= 0x7e);
}

static void smc_key_to_str(smc_key key, char out[5])
{
	out[0] = (key >> 24) & 0xff;
	out[1] = (key >> 16) & 0xff;
	out[2] = (key >> 8) & 0xff;
	out[3] = key & 0xff;
	out[4] = '\0';
}

static int macsmc_peek_read_key_locked(struct macsmc_peek *ctx, smc_key key,
				       struct apple_smc_key_info *info,
				       u8 *buf, u8 *len)
{
	size_t want;
	int ret;

	ret = apple_smc_get_key_info(ctx->smc, key, info);
	if (ret < 0)
		return ret;

	if (!(info->flags & APPLE_SMC_READABLE))
		return -EACCES;

	if (info->size == 0) {
		*len = 0;
		return 0;
	}

	want = min_t(size_t, info->size, MAX_READ);
	u8 read_len = want;
	*len = read_len;

	ret = apple_smc_read(ctx->smc, key, buf, read_len);
	if (ret < 0)
		return ret;

	return 0;
}

static int macsmc_peek_do_read_locked(struct macsmc_peek *ctx, smc_key key)
{
	struct apple_smc_key_info info;
	u8 len;
	int ret;

	ctx->last_key = key;
	ctx->last_err = 0;
	memset(&ctx->last_info, 0, sizeof(ctx->last_info));
	ctx->last_len = 0;
	memset(ctx->last_buf, 0, sizeof(ctx->last_buf));

	ret = macsmc_peek_read_key_locked(ctx, key, &info, ctx->last_buf, &len);
	if (ret < 0) {
		ctx->last_err = ret;
		return ret;
	}

	ctx->last_info = info;
	ctx->last_len = len;
	return 0;
}

static int macsmc_ieee754_to_scaled(const u8 *data, long scale, long *value)
{
	u32 bits = le32_to_cpu(get_unaligned_le32(data));
	bool negative = bits >> 31;
	int exponent = (bits >> 23) & 0xff;
	u32 mantissa = bits & 0x7fffff;
	int shift;
	s64 scaled;

	if (exponent == 0) {
		if (mantissa == 0) {
			*value = 0;
			return 0;
		}
		exponent = -126;
	} else if (exponent == 0xff) {
		return -ERANGE;
	} else {
		mantissa |= 1 << 23;
		exponent -= 127;
	}

	shift = exponent - 23;
	scaled = (s64)mantissa * scale;

	if (shift >= 0) {
		if (shift >= 63)
			return -ERANGE;
		scaled <<= shift;
	} else {
		int rshift = -shift;
		if (rshift >= 63)
			scaled = 0;
		else
			scaled = (scaled + (1LL << (rshift - 1))) >> rshift;
	}

	if (negative)
		scaled = -scaled;

	if (scaled > LONG_MAX)
		scaled = LONG_MAX;
	else if (scaled < LONG_MIN)
		scaled = LONG_MIN;

	*value = (long)scaled;
	return 0;
}

static int macsmc_peek_read_scaled_value(struct macsmc_peek *ctx, smc_key key,
					 enum macsmc_hwmon_value_kind kind,
					 long *value)
{
	u8 buf[sizeof(u32)];
	u8 len;
	struct apple_smc_key_info info;
	int ret;

	if (kind >= MACSMC_VALUE_MAX)
		return -EINVAL;

	mutex_lock(&ctx->lock);
	ret = macsmc_peek_read_key_locked(ctx, key, &info, buf, &len);
	mutex_unlock(&ctx->lock);
	if (ret < 0)
		return ret;

	if (len < sizeof(u32))
		return -EIO;

	return macsmc_ieee754_to_scaled(buf, macsmc_hwmon_value_scales[kind], value);
}

static int macsmc_peek_read_cpu_aggregate(struct macsmc_peek *ctx,
					  enum macsmc_hwmon_sensor_kind kind,
					  long *value)
{
	s64 sum = 0;
	int count = 0;
	long best = 0;
	long temp;
	int ret;
	bool first = true;

	for (unsigned int i = 0; i < MACSMC_HWMON_SENSOR_COUNT; i++) {
		const struct macsmc_hwmon_sensor_desc *desc = &macsmc_hwmon_sensors[i];

		if (!desc->cpu_hotspot || desc->kind != MACSMC_SENSOR_KIND_KEY)
			continue;

		ret = macsmc_peek_read_scaled_value(ctx, desc->key, desc->value_kind, &temp);
		if (ret < 0)
			continue;

		if (first || temp > best) {
			best = temp;
			first = false;
		}

		sum += temp;
		count++;
	}

	if (!count)
		return -EIO;

	if (kind == MACSMC_SENSOR_KIND_CPU_MAX)
		*value = best;
	else
		*value = div_s64(sum, count);

	return 0;
}

static int macsmc_peek_read_sensor(struct macsmc_peek *ctx, unsigned int idx, long *value)
{
	const struct macsmc_hwmon_sensor_desc *desc;

	if (idx >= MACSMC_HWMON_SENSOR_COUNT)
		return -EINVAL;

	desc = &macsmc_hwmon_sensors[idx];
	switch (desc->kind) {
	case MACSMC_SENSOR_KIND_KEY:
		if (!desc->key)
			return -EINVAL;
		return macsmc_peek_read_scaled_value(ctx, desc->key, desc->value_kind, value);
	case MACSMC_SENSOR_KIND_CPU_MAX:
	case MACSMC_SENSOR_KIND_CPU_AVG:
		return macsmc_peek_read_cpu_aggregate(ctx, desc->kind, value);
	default:
		return -EINVAL;
	}
}

static ssize_t macsmc_hwmon_show(struct device *dev,
				 struct device_attribute *attr,
				 char *buf)
{
	struct macsmc_peek *ctx = dev_get_drvdata(dev);
	struct macsmc_hwmon_attr *hwa;
	const struct macsmc_hwmon_sensor_desc *desc;
	long value;
	int ret;

	if (!ctx)
		return -ENODEV;

	hwa = container_of(attr, struct macsmc_hwmon_attr, attr);
	if (hwa->sensor_index >= MACSMC_HWMON_SENSOR_COUNT)
		return -EINVAL;

	desc = &macsmc_hwmon_sensors[hwa->sensor_index];
	if (hwa->kind == MACSMC_ATTR_KIND_LABEL)
		return sysfs_emit(buf, "%s\n", desc->label);

	ret = macsmc_peek_read_sensor(ctx, hwa->sensor_index, &value);
	if (ret < 0)
		return ret;

	return sysfs_emit(buf, "%ld\n", value);
}

/* ---- debugfs: req ---- */

static ssize_t req_write(struct file *f, const char __user *ubuf, size_t len, loff_t *ppos)
{
	struct macsmc_peek *ctx = f->private_data;
	char buf[64];
	char k[5];
	smc_key key;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;

	if (len == 0)
		return 0;
	if (len >= sizeof(buf))
		return -EINVAL;

	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';

	/* Accept "ABCD" plus optional whitespace/newline */
	if (sscanf(buf, " %4c", k) != 1)
		return -EINVAL;

	k[4] = '\0';
	if (!fourcc_char_ok(k[0]) || !fourcc_char_ok(k[1]) ||
	    !fourcc_char_ok(k[2]) || !fourcc_char_ok(k[3]))
		return -EINVAL;

	key = __SMC_KEY(k[0], k[1], k[2], k[3]);

	mutex_lock(&ctx->lock);
	macsmc_peek_do_read_locked(ctx, key);
	mutex_unlock(&ctx->lock);

	return len;
}

/* ---- debugfs: resp ---- */

static int resp_show(struct seq_file *s, void *unused)
{
	struct macsmc_peek *ctx = s->private;
	u32 t;
	u8 i;

	mutex_lock(&ctx->lock);

	if (ctx->last_key == 0) {
		seq_puts(s, "no request yet; write a 4-char key (e.g. TC0P) to req\n");
		goto out;
	}

	if (ctx->last_err) {
		seq_printf(s, "key=%08x err=%d\n", ctx->last_key, ctx->last_err);
		goto out;
	}

	t = ctx->last_info.type_code;

	seq_printf(s,
		   "key=%08x type=%c%c%c%c size=%u flags=0x%02x len=%u data=",
		   ctx->last_key,
		   (t >> 24) & 0xff, (t >> 16) & 0xff, (t >> 8) & 0xff, t & 0xff,
		   ctx->last_info.size,
		   ctx->last_info.flags,
		   ctx->last_len);

	for (i = 0; i < ctx->last_len; i++)
		seq_printf(s, "%02x", ctx->last_buf[i]);

	seq_putc(s, '\n');

out:
	mutex_unlock(&ctx->lock);
	return 0;
}

static int resp_open(struct inode *inode, struct file *file)
{
	return single_open(file, resp_show, inode->i_private);
}

static const struct file_operations req_fops = {
	.owner  = THIS_MODULE,
	.open   = simple_open,
	.write  = req_write,
	.llseek = noop_llseek,
};

static const struct file_operations resp_fops = {
	.owner   = THIS_MODULE,
	.open    = resp_open,
	.read    = seq_read,
	.llseek  = seq_lseek,
	.release = single_release,
};

/* ---- debugfs: list ---- */

static int list_show(struct seq_file *s, void *unused)
{
	struct macsmc_peek *ctx = s->private;
	u32 i;

	/*
	 * Dump key table: FourCC + type/size/flags.
	 * Note: this will perform many SMC transactions; it's fine for manual use.
	 */
	for (i = 0; i < ctx->smc->key_count; i++) {
		smc_key key;
		struct apple_smc_key_info info;
		char ks[5];
		u32 t;
		int ret;

		ret = apple_smc_get_key_by_index(ctx->smc, i, &key);
		if (ret < 0)
			continue;

		ret = apple_smc_get_key_info(ctx->smc, key, &info);
		if (ret < 0)
			continue;

		smc_key_to_str(key, ks);
		t = info.type_code;

		seq_printf(s, "%s type=%c%c%c%c size=%u flags=0x%02x\n",
			   ks,
			   (t >> 24) & 0xff, (t >> 16) & 0xff, (t >> 8) & 0xff, t & 0xff,
			   info.size, info.flags);
	}

	return 0;
}

static int list_open(struct inode *inode, struct file *file)
{
	return single_open(file, list_show, inode->i_private);
}

static const struct file_operations list_fops = {
	.owner   = THIS_MODULE,
	.open    = list_open,
	.read    = seq_read,
	.llseek  = seq_lseek,
	.release = single_release,
};

/* ---- platform driver ---- */

static int macsmc_peek_probe(struct platform_device *pdev)
{
	struct macsmc_peek *ctx;
	struct apple_smc *smc;
	int ret;

	/*
	 * Expect to be a child of the macsmc core device.
	 * In fallback mode we synthetically set parent to the SMC device.
	 */
	smc = dev_get_drvdata(pdev->dev.parent);
	if (!smc)
		return dev_err_probe(&pdev->dev, -ENODEV, "no parent apple_smc drvdata\n");

	ctx = devm_kzalloc(&pdev->dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->smc = smc;
	mutex_init(&ctx->lock);

	ctx->dbg_dir = debugfs_create_dir(DBG_DIR, NULL);
	if (!ctx->dbg_dir)
		return dev_err_probe(&pdev->dev, -ENOMEM, "debugfs_create_dir failed\n");

	ctx->dbg_req  = debugfs_create_file("req", 0200, ctx->dbg_dir, ctx, &req_fops);
	ctx->dbg_resp = debugfs_create_file("resp", 0400, ctx->dbg_dir, ctx, &resp_fops);
	ctx->dbg_list = debugfs_create_file("list", 0400, ctx->dbg_dir, ctx, &list_fops);

	if (!ctx->dbg_req || !ctx->dbg_resp || !ctx->dbg_list) {
		debugfs_remove_recursive(ctx->dbg_dir);
		return dev_err_probe(&pdev->dev, -ENOMEM, "debugfs_create_file failed\n");
	}

	ctx->hwmon_dev = hwmon_device_register_with_groups(&pdev->dev, "macsmc_peek",
							  ctx, macsmc_hwmon_groups);
	if (IS_ERR(ctx->hwmon_dev)) {
		ret = PTR_ERR(ctx->hwmon_dev);
		debugfs_remove_recursive(ctx->dbg_dir);
		return dev_err_probe(&pdev->dev, ret, "hwmon_device_register_with_groups failed\n");
	}

	platform_set_drvdata(pdev, ctx);
	dev_info(&pdev->dev,
		 "ready: /sys/kernel/debug/%s/{req,resp,list}; hwmon=%s\n",
		 DBG_DIR, dev_name(ctx->hwmon_dev));
	return 0;
}

static void macsmc_peek_remove(struct platform_device *pdev)
{
	struct macsmc_peek *ctx = platform_get_drvdata(pdev);

	if (ctx && ctx->hwmon_dev) {
		hwmon_device_unregister(ctx->hwmon_dev);
		ctx->hwmon_dev = NULL;
	}

	if (ctx && ctx->dbg_dir)
		debugfs_remove_recursive(ctx->dbg_dir);
}

static const struct of_device_id macsmc_peek_of_match[] = {
	{ .compatible = "asahi,macsmc-peek" },
	{ }
};
MODULE_DEVICE_TABLE(of, macsmc_peek_of_match);

static const struct platform_device_id macsmc_peek_id[] = {
	{ "macsmc-peek", 0 },
	{ }
};
MODULE_DEVICE_TABLE(platform, macsmc_peek_id);

static struct platform_driver macsmc_peek_driver = {
	.probe  = macsmc_peek_probe,
	.remove = macsmc_peek_remove,
	.driver = {
		.name = DRV_NAME,
		.of_match_table = macsmc_peek_of_match,
	},
	.id_table = macsmc_peek_id,
};

/* ---- module init/exit: create synthetic child device, then register driver ---- */

static int __init macsmc_peek_init(void)
{
	int ret;

	pr_info(DRV_NAME ": loading (parent=%s)\n", smc_parent_name);

	/* Find the existing SMC platform device by name */
	smc_parent_dev = bus_find_device_by_name(&platform_bus_type, NULL, smc_parent_name);
	if (!smc_parent_dev) {
		pr_err(DRV_NAME ": could not find platform device '%s'\n", smc_parent_name);
		return -ENODEV;
	}

	/*
	 * Create a synthetic child platform device so our driver can probe
	 * without any DT node.
	 */
	peek_pdev = platform_device_alloc("macsmc-peek", PLATFORM_DEVID_NONE);
	if (!peek_pdev) {
		ret = -ENOMEM;
		goto err_put_parent;
	}

	peek_pdev->dev.parent = smc_parent_dev;

	ret = platform_device_add(peek_pdev);
	if (ret) {
		pr_err(DRV_NAME ": platform_device_add failed: %d\n", ret);
		goto err_put_pdev;
	}

	ret = platform_driver_register(&macsmc_peek_driver);
	if (ret) {
		pr_err(DRV_NAME ": platform_driver_register failed: %d\n", ret);
		goto err_del_pdev;
	}

	pr_info(DRV_NAME ": loaded; expect /sys/kernel/debug/%s/{req,resp,list}\n", DBG_DIR);
	return 0;

err_del_pdev:
	platform_device_unregister(peek_pdev);
	peek_pdev = NULL;
	goto err_put_parent;

err_put_pdev:
	platform_device_put(peek_pdev);
	peek_pdev = NULL;
err_put_parent:
	put_device(smc_parent_dev);
	smc_parent_dev = NULL;
	return ret;
}

static void __exit macsmc_peek_exit(void)
{
	pr_info(DRV_NAME ": unloading\n");

	platform_driver_unregister(&macsmc_peek_driver);

	if (peek_pdev) {
		platform_device_unregister(peek_pdev);
		peek_pdev = NULL;
	}

	if (smc_parent_dev) {
		put_device(smc_parent_dev);
		smc_parent_dev = NULL;
	}
}

module_init(macsmc_peek_init);
module_exit(macsmc_peek_exit);

MODULE_AUTHOR("nitrogendioxide");
MODULE_DESCRIPTION("Debugfs read-only SMC key peek for Asahi macsmc");
MODULE_LICENSE("GPL");
