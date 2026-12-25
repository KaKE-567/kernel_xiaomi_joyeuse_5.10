/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The audio HAL and tinycompress of this phone were built for the 4.14 vendor
 * kernel. Its compressed audio interface has larger codec options and a time
 * stamp with 64 bit counters. Convert between both layouts at the ioctl border.
 */
#ifndef __COMPRESS_ABI414_H
#define __COMPRESS_ABI414_H

#include <linux/uaccess.h>
#include <sound/compress_params.h>
#include <sound/compress_offload.h>

struct snd_codec_414 {
	__u32 common[11];		/* id .. align, as in struct snd_codec */
	__u32 options[37];
	__u32 compr_passthr;
	__u32 flags;
	__u32 reserved[1];
} __packed __aligned(4);

struct snd_compr_params_414 {
	struct snd_compressed_buffer buffer;
	struct snd_codec_414 codec;
	__u8 no_wake_mode;
} __packed __aligned(4);

struct snd_compr_tstamp_414 {
	__u32 byte_offset;
	__u64 copied_total;
	__u32 pcm_frames;
	__u32 pcm_io_frames;
	__u32 sampling_rate;
	__u64 timestamp;
} __packed __aligned(4);

struct snd_compr_avail_414 {
	__u64 avail;
	struct snd_compr_tstamp_414 tstamp;
} __packed __aligned(4);

/* codec numbers of 4.14 and the AUDIO_COMP_FORMAT_* of the audio techpack */
static const struct { __u32 id, format; } compr_bespoke_414[] = {
	{ 0x07, 0x7 },		/* WMA */
	{ 0x09, 0x6 },		/* VORBIS */
	{ 0x0a, 0x5 },		/* FLAC */
	{ 0x17, 0x8 },		/* WMA_PRO */
	{ 0x20, 0x1 },		/* ALAC */
	{ 0x21, 0x2 },		/* APE */
	{ 0x22, 0x4 },		/* DSD */
	{ 0x23, 0x3 },		/* APTX */
};

static struct snd_compr_params *snd_compr_params_from_414(const void __user *arg)
{
	struct snd_compr_params_414 *old;
	struct snd_compr_params *params;
	struct snd_enc_generic *generic;
	int i;

	BUILD_BUG_ON(sizeof(*old) != 216);
	BUILD_BUG_ON(sizeof(struct snd_compr_tstamp_414) != 32);
	BUILD_BUG_ON(offsetof(struct snd_codec, options) != sizeof(old->codec.common));

	old = memdup_user(arg, sizeof(*old));
	if (IS_ERR(old))
		return ERR_CAST(old);

	params = kzalloc(sizeof(*params), GFP_KERNEL);
	if (!params) {
		kfree(old);
		return ERR_PTR(-ENOMEM);
	}

	params->buffer = old->buffer;
	params->no_wake_mode = old->no_wake_mode;
	memcpy(&params->codec, old->codec.common, sizeof(old->codec.common));
	params->codec.reserved[0] = old->codec.compr_passthr;
	params->codec.reserved[1] = old->codec.flags;
	params->codec.reserved[2] = old->codec.reserved[0];

	generic = &params->codec.options.generic;
	for (i = 0; i < ARRAY_SIZE(compr_bespoke_414); i++) {
		if (params->codec.id != compr_bespoke_414[i].id)
			continue;
		params->codec.id = SND_AUDIOCODEC_BESPOKE;
		generic->reserved[0] = compr_bespoke_414[i].format;
		memcpy(&generic->reserved[1], old->codec.options,
			sizeof(generic->reserved) - sizeof(generic->reserved[0]));
		break;
	}
	if (i == ARRAY_SIZE(compr_bespoke_414))
		memcpy(&params->codec.options, old->codec.options,
			sizeof(params->codec.options));

	kfree(old);
	return params;
}

static void snd_compr_tstamp_to_414(struct snd_compr_tstamp_414 *old,
	const struct snd_compr_tstamp *tstamp)
{
	memset(old, 0, sizeof(*old));
	old->byte_offset = tstamp->byte_offset;
	old->copied_total = tstamp->copied_total;
	old->pcm_frames = tstamp->pcm_frames;
	old->pcm_io_frames = tstamp->pcm_io_frames;
	old->sampling_rate = tstamp->sampling_rate;
}

#endif /* __COMPRESS_ABI414_H */
