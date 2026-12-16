/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Apple CS8409 + CS42L83 HDA codec support (shared internal header)
 *
 * Based on out-of-tree work by Davidjo (snd_hda_macbookpro) and
 * Alexander Egorenkov (snd-hda-codec-cs8409).
 */

#ifndef __CS8409_APPLE_H
#define __CS8409_APPLE_H

#include "cs8409.h"

#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/sched.h>
#include <linux/input-event-codes.h>

/* CS8409 */
#define CS8409_IDX_DEV_CFG     CS8409_PIN_AFG
#define CS8409_VENDOR_NID      CS8409_PIN_VENDOR_WIDGET
#define CS8409_BEEP_NID        CS8409_PIN_BEEP_GEN

#define CS8409_CS42L83_HP_PIN_NID                       CS8409_PIN_ASP2_TRANSMITTER_A
#define CS8409_CS42L83_HP_MIC_PIN_NID                   CS8409_PIN_ASP2_RECEIVER_A
#define CS8409_CS42L83_MACBOOK_MIC_PIN_NID              CS8409_PIN_DMIC1_IN
#define CS8409_CS42L83_MACBOOK_LINEIN_PIN_NID           CS8409_PIN_DMIC2_IN
#define CS8409_CS42L83_IMAC_MIC_PIN_NID                 CS8409_PIN_DMIC2_IN
#define CS8409_CS42L83_IMAC_LINEIN_PIN_NID              CS8409_PIN_DMIC1_IN
#define CS8409_CS42L83_MACBOOK_LINEIN_ADC_PIN_NID       CS8409_PIN_DMIC2
#define CS8409_CS42L83_IMAC_LINEIN_ADC_PIN_NID          CS8409_PIN_DMIC1

#define CS42L83_I2C_ADDR	0x90
#define CS8409_CS42L83_RESET	0x02
#define CS8409_CS42L83_INT	0x01

/* CS42L83 registers not defined in <sound/cs42l42.h> */
#define CS42L83_TEST_KEY		(CS42L42_PAGE_10 + 0x7E)
#define CS42L83_HS_CTL_UNDOC		(CS42L42_PAGE_1B + 0x08)
#define CS42L83_DET_INT1_STATUS		(CS42L42_PAGE_1B + 0x7B)
#define CS42L83_DET_INT2_STATUS		(CS42L42_PAGE_1B + 0x7C)
#define CS42L83_CLASSH_CTL		(CS42L42_PAGE_21 + 0x02)

/* TAS5764L speaker amplifier registers (iMac) */
#define TAS5764_POWER_CTRL		0x01
#define TAS5764_DIGITAL_CTRL		0x02
#define TAS5764_VOL_CTRL		0x03
#define TAS5764_CH_VOL			0x04
#define TAS5764_ANALOG_CTRL		0x06
#define TAS5764_FAULT_CFG		0x08
#define TAS5764_DIGITAL_CLIP1		0x10
#define TAS5764_DIGITAL_CLIP2		0x11
#define TAS5764_REG_13			0x13
#define TAS5764_REG_14			0x14

/* MAX98706 speaker amplifier registers (MacBook Pro 15") */
#define MAX98706_IRQ_STATUS		0x03
#define MAX98706_IRQ_STATE		0x04
#define MAX98706_REG_09			0x09
#define MAX98706_REG_0A			0x0A
#define MAX98706_IRQ_CLEAR		0x0C
#define MAX98706_REG_0F			0x0F
#define MAX98706_PCM_MODE		0x10
#define MAX98706_PCM_CLK		0x11
#define MAX98706_PCM_CFG		0x14
#define MAX98706_PCM_RX_EN		0x15
#define MAX98706_PCM_TX_EN		0x16
#define MAX98706_PCM_RX_SRC		0x18
#define MAX98706_PCM_TX_SRC		0x19
#define MAX98706_SW_RESET		0x1C
#define MAX98706_SPK_VOL		0x2D
#define MAX98706_SPK_GAIN		0x2E
#define MAX98706_REG_4A			0x4A
#define MAX98706_REG_4D			0x4D
#define MAX98706_GLOBAL_EN		0x50
#define MAX98706_RESET_CTRL		0x51
#define MAX98706_REG_55			0x55

/* SSM3515 speaker amplifier registers (MacBook Pro 13") */
#define SSM3515_PWR_CTRL		0x00
#define SSM3515_GEC_CTRL		0x01
#define SSM3515_DAC_CTRL		0x02
#define SSM3515_DAC_VOL			0x03
#define SSM3515_SAI_CTRL1		0x04
#define SSM3515_SAI_CTRL2		0x05

enum cs8409_apple_amp_type {
	CS8409_APPLE_AMP_TAS5764,
	CS8409_APPLE_AMP_SSM3515,
	CS8409_APPLE_AMP_MAX98706,
};

struct cs8409_apple_model {
	enum cs8409_apple_amp_type amp_type;
	u8 amp_addrs[4]; /* L tweeter, L woofer, R tweeter, R woofer */
	u8 gpio_mask;
	u8 gpio_ur_mask;
	u8 cs42l83_reset_mask;
	u8 amp_gpio_dir;
	u8 amp_gpio_data;
	u8 amp_gpio_mask;
	u8 spk_id_gpio_masks[2];
	bool tip_sense_invert;
	bool has_hw_spk_vol;
	hda_nid_t intmike_nid;
	hda_nid_t intmike_adc_nid;
	hda_nid_t linein_nid;
	hda_nid_t linein_amp_nid;
	u16 reg9_intmike_dmic_mo;
	u16 reg82_intmike_dmic_scl;
	u16 reg82_linein_dmic_scl;
};

struct unsol_item {
	struct list_head list;
	unsigned int idx;
	unsigned int res;
};

struct hda_cvt_setup_apple {
	hda_nid_t nid;
	u8 stream_tag;
	u8 channel_id;
	u16 format_id;
	unsigned char active;   /* cvt is currently used */
	unsigned char dirty;    /* setups should be cleared */
};

struct cs8409_apple_state {
	struct hda_codec *codec;
	struct sub_codec cs42l83_codec;
	const struct cs8409_apple_model *model;

	/* Serializes jack handler, PCM prepare/cleanup, PM work, and mixer kctls */
	struct mutex mutex;
	struct task_struct *mutex_owner;
	struct work_struct resume_jack_work;
	struct notifier_block pm_nb;
	bool pm_nb_registered;

	/* Deferred unsolicited-event queue used around verb blocks */
	int block_unsol;
	struct list_head unsol_list;
	struct unsol_item unsol_items_prealloc[10];
	int unsol_items_prealloc_used[10];

	struct hda_cvt_setup_apple nid_0x02;
	struct hda_cvt_setup_apple nid_0x03;
	struct hda_cvt_setup_apple nid_0x0a;
	struct hda_cvt_setup_apple nid_0x22;
	struct hda_cvt_setup_apple nid_0x23;
	struct hda_cvt_setup_apple nid_0x1a;

	int jack_present;
	int headset_type;
	int have_mike;
	int have_buttons;
	int stream_channels;
	int playing;
	int capturing;
	int capturing_headset;

	unsigned int spk_vol[2];   /* TAS5764L hardware volume L/R (0x00..0xcf) */
	unsigned int spk_mute[2];  /* TAS5764L hardware mute L/R (0=unmuted, 1=muted) */
	unsigned int hp_vol[2];    /* CS42L83 hardware volume L/R (0..63, 63=0dB, 0=mute) */
	unsigned int hp_mute[2];   /* CS42L83 hardware mute L/R (0=unmuted, 1=muted) */
	unsigned int mic_vol;      /* CS42L83 ADC volume (0..109 -> -97..+12dB, 0=mute) */
	unsigned int mic_mute;     /* CS42L83 ADC mute (0=unmuted, 1=muted) */
	unsigned int mic_boost;    /* CS42L83 ADC +20dB digital boost (0=0dB, 1=+20dB) */

	unsigned int boot_gpio_mask;
	unsigned int boot_gpio_dir;
	bool headset_mic_configured;
	bool jack_report_pending;
	bool button_release_pending;
	unsigned int button_seq;

	int headset_play_format_setup_needed;
	int headset_capture_format_setup_needed;
	int headset_phase;
	int headset_enable;
	int play_init_count;
	int capture_init_count;
};

static inline struct cs8409_apple_state *cs8409_apple_state(struct hda_codec *codec)
{
	struct cs8409_spec *spec = codec ? codec->spec : NULL;

	return spec ? READ_ONCE(spec->apple) : NULL;
}

/* Internal cross-file prototypes: cs8409-apple.c */
hda_nid_t cs_8409_get_active_capture_nid(struct hda_codec *codec,
						struct hda_pcm_stream *hinfo);
void cs_8409_cs42l83_mark_jack(struct hda_codec *codec);
void cs_8409_cs42l83_jack_report_sync(struct hda_codec *codec);
void cs_8409_apple_mute_hp(struct hda_codec *codec);
void cs_8409_apple_unmute_hp(struct hda_codec *codec);

/* Internal cross-file prototypes: cs8409-apple-i2c.c */
unsigned int hda_set_node_power_state(struct hda_codec *codec, hda_nid_t nid, unsigned int power_state);
void snd_hda_double_reset(struct hda_codec *codec);

static inline int cs42l83_i2c_read(struct hda_codec *codec, unsigned int reg)
{
	struct cs8409_spec *spec;

	if (!codec || !codec->spec)
		return -ENODEV;
	spec = codec->spec;
	return cs8409_i2c_read(spec->scodecs[CS8409_CODEC0], reg);
}

static inline int cs42l83_i2c_write(struct hda_codec *codec, unsigned int reg,
				    unsigned int val)
{
	struct cs8409_spec *spec;

	if (!codec || !codec->spec)
		return -ENODEV;
	spec = codec->spec;
	return cs8409_i2c_write(spec->scodecs[CS8409_CODEC0], reg, val);
}

static inline int cs42l83_i2c_update_bits(struct hda_codec *codec,
					  unsigned int reg, unsigned int mask,
					  unsigned int val)
{
	struct cs8409_spec *spec;

	if (!codec || !codec->spec)
		return -ENODEV;
	spec = codec->spec;
	return cs8409_i2c_update_bits(spec->scodecs[CS8409_CODEC0], reg, mask, val);
}

static inline int cs42l83_i2c_bulk_write(struct hda_codec *codec,
					 const struct cs8409_i2c_param *seq,
					 int count)
{
	struct cs8409_spec *spec;

	if (!codec || !codec->spec)
		return -ENODEV;
	spec = codec->spec;
	return cs8409_i2c_bulk_write(spec->scodecs[CS8409_CODEC0], seq, count);
}
void cs42l83_headset_button_detect_interrupts_off(struct hda_codec *codec);
void cs42l83_headset_set_hpout_clamp_disable(struct hda_codec *codec);
void cs42l83_complete_jack_detect(struct hda_codec *codec);
void cs42l83_power_hs_bias_on(struct hda_codec *codec);
void cs42l83_enable_hs_auto_int_on(struct hda_codec *codec);
void cs42l83_unplug_interrupt_setup(struct hda_codec *codec);
void cs42l83_set_hpout_pulldown_off(struct hda_codec *codec);
void cs42l83_headset_detect_on(struct hda_codec *codec);
void cs42l83_headset_detect_off(struct hda_codec *codec);
void cs42l83_enable_hs_auto_int_off(struct hda_codec *codec);
int cs42l83_headset_type(struct hda_codec *codec);
void cs42l83_set_hpout_pulldown_on(struct hda_codec *codec);
void cs42l83_set_hpout_clamp_enable(struct hda_codec *codec);
void cs42l83_headset_mike_detect_off(struct hda_codec *codec);
void cs42l83_power_hs_bias_off(struct hda_codec *codec);
void cs42l83_enable_hsbias_auto_clamp_on(struct hda_codec *codec);
void cs42l83_enable_hsbias_auto_clamp_off0(struct hda_codec *codec);
void cs42l83_setup_button_detect(struct hda_codec *codec);
void cs42l83_power_hs_bias_button_on(struct hda_codec *codec);
void cs42l83_enable_hsbias_auto_clamp_off1(struct hda_codec *codec);
int cs42l83_handle_button_detect(struct hda_codec *codec);
int cs42l83_mike_connected(struct hda_codec *codec);
void cs42l83_configure_int_mclk(struct hda_codec *codec);
void cs42l83_power_onoff(struct hda_codec *codec, bool onflag);
void cs42l83_configure_serial_port(struct hda_codec *codec);
void cs42l83_output_set_input_sample_rate(struct hda_codec *codec);
void cs42l83_setup_audio_output(struct hda_codec *codec);
void cs42l83_buffers_onoff(struct hda_codec *codec, bool onflag);
void cs42l83_headset_enable_on(struct hda_codec *codec);
void cs42l83_plugin_interrupt_setup(struct hda_codec *codec);
void cs42l83_headset_detect2_off(struct hda_codec *codec);
void cs42l83_enable_hsbias_auto_clamp_off3(struct hda_codec *codec);
void cs42l83_disable_button_interrupts(struct hda_codec *codec);
void cs42l83_unplug_headset_detect_off(struct hda_codec *codec);
void cs42l83_headset_switch_control(struct hda_codec *codec);
void cs42l83_headset_enable_off(struct hda_codec *codec);
void cs42l83_power_off_codec_output(struct hda_codec *codec);
void cs42l83_power_off_codec_input(struct hda_codec *codec);
void cs42l83_input_set_output_sample_rate(struct hda_codec *codec);
void cs42l83_mike_setup_audio_input(struct hda_codec *codec);
void cs42l83_mike_enable(struct hda_codec *codec);
void cs42l83_mike_disable(struct hda_codec *codec);
void cs42l83_headset_mike_pin_enable(struct hda_codec *codec);
void cs42l83_configure_headset_button_interrupts(struct hda_codec *codec);
void cs42l83_enable_hsbias_auto_clamp_off2(struct hda_codec *codec);
void cs42l83_hsbias_sense_on(struct hda_codec *codec);
void cs42l83_headset_mike_adc_unmutevol(struct hda_codec *codec, int unmute);

/* Internal cross-file prototypes: cs8409-apple-hw.c */
bool cs_8409_apple_jack_changed(struct hda_codec *codec);
void cs_8409_apple_reconcile_jack(struct hda_codec *codec);
void cs42l83_set_power_state_on(struct hda_codec *codec, int instate);
void cs_8409_set_headset_input_src(struct hda_codec *codec, bool headset);
int cs_8409_boot_setup(struct hda_codec *codec);
void cs_8409_cs42l83_unsolicited_response(struct hda_codec *codec, unsigned int res);
void cs_8409_pcm_playback_pre_prepare_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec,
                               unsigned int stream_tag, unsigned int format, struct snd_pcm_substream *substream,
                               int action);
void cs_8409_playback_pcm_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec, struct snd_pcm_substream *substream, int action);
void cs_8409_pcm_capture_pre_prepare_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec,
                               unsigned int stream_tag, unsigned int format, struct snd_pcm_substream *substream,
                               int action);
void cs_8409_capture_pcm_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec, struct snd_pcm_substream *substream, int action);

#endif /* __CS8409_APPLE_H */
