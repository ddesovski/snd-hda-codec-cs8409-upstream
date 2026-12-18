// SPDX-License-Identifier: GPL-2.0-or-later
/* Apple CS8409 TDM/amp hardware programming & headset state machine */

#include "cs8409-apple.h"

/*
 * Packed CS42L83 interrupt status layout:
 * (DET_INT1 << 16) | (DET_INT2 << 8) | CODEC_STATUS
 */
#define CS8409_APPLE_IRQ_TIP_SENSE_PLUG			BIT(22)
#define CS8409_APPLE_IRQ_TIP_SENSE_UNPLUG		BIT(21)
#define CS8409_APPLE_IRQ_BUTTON_RELEASE			BIT(20)
#define CS8409_APPLE_IRQ_BUTTON_UP_PRESS		BIT(17)
#define CS8409_APPLE_IRQ_BUTTON_DOWN_PRESS		BIT(16)
#define CS8409_APPLE_IRQ_BUTTON_DETECT_MAIN		(BIT(12) | BIT(11))
#define CS8409_APPLE_IRQ_BUTTON_TOGGLE_UP_PRESS		BIT(9)
#define CS8409_APPLE_IRQ_BUTTON_TOGGLE_DOWN_PRESS	BIT(8)
#define CS8409_APPLE_IRQ_HSDET_AUTO_DONE		BIT(1)
#define CS8409_APPLE_IRQ_PDN_DONE			BIT(0)

/* CS42L42_DET_STATUS2 button/mic-detect status bits */
#define CS8409_APPLE_IRQ_BUTTON_DETECT_MASK		(BIT(6) | BIT(5))
#define CS8409_APPLE_IRQ_MIC_CONNECT			BIT(1)

enum cs42l83_op_type {
	CS42L83_W,
	CS42L83_R,
	CS42L83_RW,
	CS42L83_UPD,
	CS42L83_MSLEEP,
	CS42L83_USLEEP,
};

struct cs42l83_op {
	u8 type;
	u16 reg;
	u8 val;
	u8 mask;
};

#define CS42L83_OP_W(r, v)	{ .type = CS42L83_W, .reg = (r), .val = (v) }
#define CS42L83_OP_R(r)		{ .type = CS42L83_R, .reg = (r) }
#define CS42L83_OP_RW(r, v)	{ .type = CS42L83_RW, .reg = (r), .val = (v) }
#define CS42L83_OP_UPD(r, m, v)	{ .type = CS42L83_UPD, .reg = (r), .val = (v), .mask = (m) }
#define CS42L83_OP_MSLEEP(ms)	{ .type = CS42L83_MSLEEP, .val = (ms) }
#define CS42L83_OP_USLEEP(us)	{ .type = CS42L83_USLEEP, .reg = (us) }

static int cs42l83_run_ops(struct hda_codec *codec,
			   const struct cs42l83_op *ops, unsigned int n)
{
	int err = 0;
	unsigned int i;

	for (i = 0; i < n; i++) {
		int r = 0;

		switch (ops[i].type) {
		case CS42L83_W:
			r = cs42l83_i2c_write(codec, ops[i].reg, ops[i].val);
			break;
		case CS42L83_R:
			r = cs42l83_i2c_read(codec, ops[i].reg);
			break;
		case CS42L83_RW:
			r = cs42l83_i2c_read(codec, ops[i].reg);
			if (r < 0 && !err)
				err = r;
			r = cs42l83_i2c_write(codec, ops[i].reg, ops[i].val);
			break;
		case CS42L83_UPD:
			r = cs42l83_i2c_update_bits(codec, ops[i].reg,
						    ops[i].mask, ops[i].val);
			break;
		case CS42L83_MSLEEP:
			msleep(ops[i].val);
			break;
		case CS42L83_USLEEP:
			usleep_range(ops[i].reg,
				     ops[i].reg + ops[i].reg / 4);
			break;
		}
		if (r < 0 && !err)
			err = r;
	}
	return err;
}

static unsigned int cs8409_apple_set_node_power(struct hda_codec *codec,
						hda_nid_t nid,
						unsigned int power_state)
{
	unsigned int wcaps = get_wcaps(codec, nid);
	unsigned int state;

	state = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_POWER_STATE, 0);
	if (state & AC_PWRST_ERROR) {
		codec_warn(codec, "node 0x%02x power state error 0x%04x\n",
			   nid, state);
		return state;
	}

	if (((state >> 4) & 0x0f) != power_state ||
	    (state & 0x0f) != power_state) {
		if (nid == CS8409_PIN_AFG || (wcaps & AC_WCAP_POWER)) {
			snd_hda_codec_write(codec, nid, 0,
					    AC_VERB_SET_POWER_STATE,
					    power_state);
			state = snd_hda_sync_power_state(codec, nid,
							 power_state);
		} else {
			codec_dbg(codec, "node 0x%02x has no power control\n",
				  nid);
		}
	}

	return state;
}

static void cs8409_apple_afg_reset(struct hda_codec *codec)
{
	snd_hda_codec_write(codec, codec->core.afg, 0, 0xfff, 0);
	msleep(1);
}

static const struct cs42l83_op cs42l83_det_int1_plug_ops[] = {
	CS42L83_OP_R(CS42L83_DET_INT1_STATUS),
	CS42L83_OP_RW(CS42L42_DET_INT1_MASK, 0xa0),
};

static const struct cs42l83_op cs42l83_det_int1_unplug_ops[] = {
	CS42L83_OP_R(CS42L83_DET_INT1_STATUS),
	CS42L83_OP_RW(CS42L42_DET_INT1_MASK, 0xc0),
};

static void cs42l83_det_int1_setup(struct hda_codec *codec, bool plug)
{
	if (plug)
		cs42l83_run_ops(codec, cs42l83_det_int1_plug_ops,
				ARRAY_SIZE(cs42l83_det_int1_plug_ops));
	else
		cs42l83_run_ops(codec, cs42l83_det_int1_unplug_ops,
				ARRAY_SIZE(cs42l83_det_int1_unplug_ops));
}

static const struct cs42l83_op cs42l83_plugin_handle_ops[] = {
	CS42L83_OP_R(CS42L83_DET_INT2_STATUS),
	CS42L83_OP_RW(CS42L42_DET_INT2_MASK, 0xff),
	CS42L83_OP_W(CS42L42_DET_INT2_MASK, 0xff),
	CS42L83_OP_RW(CS42L42_DAC_CTL2, 0x06),
	CS42L83_OP_MSLEEP(1),
};

static const struct cs42l83_op cs42l83_plug_detect_pre_ops[] = {
	CS42L83_OP_RW(CS42L42_MIC_DET_CTL1, 0xb5),
	CS42L83_OP_RW(CS42L42_MISC_DET_CTL, 0x01),
	CS42L83_OP_R(CS42L42_MISC_DET_CTL),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x08),
	CS42L83_OP_W(CS42L42_MISC_DET_CTL, 0x07),
	CS42L83_OP_MSLEEP(20),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x00),
	CS42L83_OP_RW(CS42L42_CODEC_INT_MASK, 0x01),
};

static const struct cs42l83_op cs42l83_plug_detect_post_ops[] = {
	CS42L83_OP_UPD(CS42L42_DAC_CTL2, 0xf0, 0x80),
	/* Allow HSBIAS to finish settling before starting auto headset detect */
	CS42L83_OP_USLEEP(20000),
	CS42L83_OP_RW(CS42L42_HSDET_CTL1, 0x72),
	CS42L83_OP_R(CS42L42_HSDET_CTL2),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0xc2),
};

static const struct cs42l83_op cs42l83_hs_auto_int_off_ops[] = {
	CS42L83_OP_RW(CS42L42_CODEC_INT_MASK, 0x03),
};

static const struct cs42l83_op cs42l83_hs_detect_finish_ops[] = {
	CS42L83_OP_RW(CS42L42_HSDET_CTL1, 0x72),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x82),
	CS42L83_OP_RW(CS42L42_DAC_CTL2, 0x06),
	CS42L83_OP_MSLEEP(1),
	CS42L83_OP_UPD(CS42L42_DAC_CTL2, 0x04, 0x00),
	CS42L83_OP_MSLEEP(1),
};

static const struct cs42l83_op cs42l83_hs_mic_btn_detect_ops[] = {
	CS42L83_OP_RW(CS42L42_HSBIAS_SC_AUTOCTL, 0x03),
	CS42L83_OP_RW(CS42L42_HSBIAS_SC_AUTOCTL, 0x03),
	CS42L83_OP_W(CS42L42_HSBIAS_SC_AUTOCTL, 0x46),
	CS42L83_OP_R(CS42L42_MISC_DET_CTL),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x8a),
	CS42L83_OP_W(CS42L42_MISC_DET_CTL, 0x03),
	CS42L83_OP_MSLEEP(40),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x82),
	CS42L83_OP_MSLEEP(20),
	CS42L83_OP_R(CS42L83_DET_INT2_STATUS),
	CS42L83_OP_RW(CS42L42_DET_INT2_MASK, 0xe7),
	CS42L83_OP_RW(CS42L42_MIC_DET_CTL2, 0x3f),
	CS42L83_OP_RW(CS42L42_MISC_DET_CTL, 0x03),
	CS42L83_OP_R(CS42L42_DET_STATUS2),
	CS42L83_OP_RW(CS42L42_MISC_DET_CTL, 0x1b),
	CS42L83_OP_RW(CS42L42_MISC_DET_CTL, 0x9b),
	CS42L83_OP_R(CS42L42_MISC_DET_CTL),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x8a),
	CS42L83_OP_W(CS42L42_MISC_DET_CTL, 0x9f),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x82),
	CS42L83_OP_RW(CS42L42_HSBIAS_SC_AUTOCTL, 0x06),
	CS42L83_OP_W(CS42L42_HSBIAS_SC_AUTOCTL, 0x46),
};

static const struct cs42l83_op cs42l83_hs_nomic_ops[] = {
	CS42L83_OP_RW(CS42L42_MISC_DET_CTL, 0x07),
	CS42L83_OP_R(CS42L42_MISC_DET_CTL),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x8a),
	CS42L83_OP_W(CS42L42_MISC_DET_CTL, 0x03),
	CS42L83_OP_MSLEEP(40),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x82),
	CS42L83_OP_MSLEEP(20),
};

static const struct cs42l83_op cs42l83_btn_irq_enable_ops[] = {
	CS42L83_OP_R(CS42L83_DET_INT2_STATUS),
	CS42L83_OP_RW(CS42L42_DET_INT2_MASK, 0xdc),
	CS42L83_OP_RW(CS42L42_HSBIAS_SC_AUTOCTL, 0x06),
	CS42L83_OP_W(CS42L42_HSBIAS_SC_AUTOCTL, 0x46),
	CS42L83_OP_UPD(CS42L42_HSBIAS_SC_AUTOCTL, 0x80, 0x80),
};

static const struct cs42l83_op cs42l83_play_setup_pre_ops[] = {
	CS42L83_OP_RW(CS42L42_SRC_CTL, 0x10),
	CS42L83_OP_W(CS42L42_MCLK_CTL, 0x02),
	CS42L83_OP_W(CS42L42_PLL_DIV_CFG1, 0x02),
	CS42L83_OP_W(CS42L42_PLL_DIV_FRAC0, 0xff),
	CS42L83_OP_W(CS42L42_PLL_DIV_FRAC1, 0x9c),
	CS42L83_OP_W(CS42L42_PLL_DIV_FRAC2, 0x70),
	CS42L83_OP_W(CS42L42_PLL_DIV_INT, 0x2e),
	CS42L83_OP_W(CS42L42_PLL_CTL4, 0x03),
	CS42L83_OP_W(CS42L42_PLL_CAL_RATIO, 0x5d),
	CS42L83_OP_W(CS42L42_PLL_CTL3, 0x10),
	CS42L83_OP_W(CS42L42_PLL_CTL1, 0x01),
	CS42L83_OP_W(CS42L42_FSYNC_P_LOWER, 0xff),
	CS42L83_OP_W(CS42L42_FSYNC_P_UPPER, 0x00),
	CS42L83_OP_RW(CS42L42_MCLK_SRC_SEL, 0x00),
	CS42L83_OP_W(CS42L42_ASP_FRM_CFG, 0x00),
	CS42L83_OP_RW(CS42L42_ASP_CLK_CFG, 0x20),
	CS42L83_OP_W(CS42L42_PLL_CTL1, 0x01),
	CS42L83_OP_W(CS42L42_OSC_SWITCH, 0x01),
	CS42L83_OP_RW(CS42L42_SP_TX_ISOC_CTL, 0x05),
	CS42L83_OP_RW(CS42L42_SP_RX_ISOC_CTL, 0x05),
	CS42L83_OP_RW(CS42L42_SP_RX_FS, 0x8a),
	CS42L83_OP_RW(CS42L42_SP_TX_FS, 0xca),
	CS42L83_OP_RW(CS42L42_ASP_FRM_CFG, 0x02),
	CS42L83_OP_RW(CS42L42_SRC_SDIN_FS, 0x4a),
	CS42L83_OP_RW(CS42L42_SP_RX_FS, 0x8a),
	CS42L83_OP_RW(CS42L42_IN_ASRC_CLK, 0x00),
	CS42L83_OP_UPD(CS42L42_FS_RATE_EN, 0x01, 0x01),
};

static const struct cs42l83_op cs42l83_power_off_ops[] = {
	CS42L83_OP_W(CS42L42_OSC_SWITCH, 0x00),
	CS42L83_OP_W(CS42L42_PLL_CTL1, 0x00),
};

static const struct cs42l83_op cs42l83_power_off_output_ops[] = {
	CS42L83_OP_UPD(CS42L42_PWR_CTL1, 0x08, 0x08),
	CS42L83_OP_UPD(CS42L42_PWR_CTL1, 0x60, 0x60),
};

static const struct cs42l83_op cs42l83_power_off_input_ops[] = {
	CS42L83_OP_UPD(CS42L42_PWR_CTL1, 0x04, 0x04),
	CS42L83_OP_UPD(CS42L42_PWR_CTL1, 0x80, 0x80),
};

static const struct cs42l83_op cs42l83_mic_input_enable_ops[] = {
	CS42L83_OP_RW(CS42L42_SRC_SDOUT_FS, 0x4a),
	CS42L83_OP_RW(CS42L42_SP_TX_FS, 0xca),
	CS42L83_OP_RW(CS42L42_OUT_ASRC_CLK, 0x00),
	CS42L83_OP_UPD(CS42L42_FS_RATE_EN, 0x02, 0x02),
	CS42L83_OP_RW(CS42L42_ASP_TX_CH_AP_RES, 0x0a),
	CS42L83_OP_W(CS42L42_ASP_TX_CH1_BIT_LSB, 0x00),
	CS42L83_OP_W(CS42L42_ASP_TX_CH2_BIT_LSB, 0x20),
	CS42L83_OP_W(CS42L42_ASP_TX_CH_EN, 0x03),
	CS42L83_OP_W(CS42L42_ASP_TX_SZ_EN, 0x01),
};

static const struct cs42l83_op cs42l83_mic_disable_ops[] = {
	CS42L83_OP_W(CS42L42_ASP_TX_SZ_EN, 0x00),
	CS42L83_OP_W(CS42L42_ASP_TX_CH_EN, 0x00),
};

static const struct cs42l83_op cs42l83_unplug_init_ops[] = {
	CS42L83_OP_R(CS42L83_DET_INT1_STATUS),
	CS42L83_OP_RW(CS42L42_DET_INT1_MASK, 0xa0),
	CS42L83_OP_RW(CS42L42_CODEC_INT_MASK, 0x03),
	CS42L83_OP_R(CS42L83_DET_INT2_STATUS),
	CS42L83_OP_RW(CS42L42_DET_INT2_MASK, 0xff),
	CS42L83_OP_RW(CS42L42_MISC_DET_CTL, 0x03),
};

static const struct cs42l83_op cs42l83_unplug_mic_ops[] = {
	CS42L83_OP_R(CS42L42_MISC_DET_CTL),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x8a),
	CS42L83_OP_W(CS42L42_MISC_DET_CTL, 0x03),
	CS42L83_OP_MSLEEP(40),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x82),
	CS42L83_OP_MSLEEP(20),
	CS42L83_OP_RW(CS42L42_HSBIAS_SC_AUTOCTL, 0x06),
	CS42L83_OP_W(CS42L42_HSBIAS_SC_AUTOCTL, 0x46),
	CS42L83_OP_R(CS42L83_DET_INT2_STATUS),
	CS42L83_OP_RW(CS42L42_DET_INT2_MASK, 0xff),
	CS42L83_OP_W(CS42L42_DET_INT2_MASK, 0xff),
};

static const struct cs42l83_op cs42l83_unplug_finish_ops[] = {
	CS42L83_OP_RW(CS42L42_HSDET_CTL1, 0x72),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x82),
	CS42L83_OP_RW(CS42L42_HSDET_CTL2, 0x42),
	CS42L83_OP_W(CS42L42_HS_SWITCH_CTL, 0xa6),
};

static int cs42l83_handle_button_detect(struct hda_codec *codec)
{
	int ret_mask;
	int ret_sense;
	int ret_state1 = 0;
	int ret_state2 = 0;

	ret_mask = cs42l83_i2c_read(codec, CS42L42_DET_INT2_MASK);
	if (ret_mask < 0 || (~ret_mask & 0x18) != 0x18) {
		codec_warn(codec, "invalid button detect mask 0x%08x\n",
			   ret_mask);
		return 0;
	}

	cs42l83_i2c_read(codec, CS42L83_DET_INT2_STATUS);
	cs42l83_i2c_read(codec, CS42L42_DET_INT2_MASK);
	cs42l83_i2c_write(codec, CS42L42_DET_INT2_MASK, 0x00ff);
	ret_sense = cs42l83_i2c_read(codec, CS42L42_DET_STATUS1);
	ret_state1 = cs42l83_i2c_read(codec, CS42L42_DET_STATUS2);
	ret_state2 = cs42l83_i2c_read(codec, CS42L42_DET_STATUS2);
	cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);
	cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x001f);
	if (ret_sense < 0 || ret_state1 < 0 || ret_state2 < 0)
		return 0;

	return ((ret_sense & 0xff) << 16) | ((ret_state2 & 0xff) << 8) |
	       (ret_state1 & 0xff);
}

static int cs42l83_mic_connected(struct hda_codec *codec)
{
	int ret_connect = 0;

	cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);
	cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x001e);
	cs42l83_i2c_read(codec, CS42L42_MIC_DET_CTL1);
	cs42l83_i2c_write(codec, CS42L42_MIC_DET_CTL1, 0x00b5);
	ret_connect = cs42l83_i2c_read(codec, CS42L42_DET_STATUS2);
	cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x001f);
	if (ret_connect < 0)
		return 0;

	return ret_connect;
}

static void cs42l83_setup_audio_output(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int vol_l, vol_r;

	cs42l83_i2c_write(codec, CS42L42_DAC_CTL2, 0x0002);
	cs42l83_i2c_read(codec, CS42L42_HP_CTL);
	cs42l83_i2c_write(codec, CS42L42_HP_CTL, 0x000d);
	if (!apple)
		return;
	vol_l = (apple->hp_mute[0] || apple->hp_vol[0] == 0) ?
		0x3f : (63 - min_t(unsigned int, apple->hp_vol[0], 63));
	vol_r = (apple->hp_mute[1] || apple->hp_vol[1] == 0) ?
		0x3f : (63 - min_t(unsigned int, apple->hp_vol[1], 63));
	cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_CH1_BIT_LSB, 0x0000);
	cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_CH2_BIT_LSB, 0x0020);
	cs42l83_i2c_write(codec, CS42L42_MIXER_CHA_VOL, vol_l);
	cs42l83_i2c_write(codec, CS42L42_MIXER_CHB_VOL, vol_r);
	cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_CH1_AP_RES, 0x0002);
	cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_CH2_AP_RES, 0x0002);
	cs42l83_i2c_read(codec, CS42L42_SLOW_START_ENABLE);
	cs42l83_i2c_write(codec, CS42L42_SLOW_START_ENABLE, 0x0000);
}

static int cs42l83_write_test_seq(struct hda_codec *codec,
				  const struct cs8409_i2c_param *seq, int count)
{
	int ret = cs42l83_i2c_bulk_write(codec, seq, count);

	if (ret < 0 && ret != -EPERM && ret != -ENODEV) {
		int relock;

		cs8409_i2c_reset_cache(codec);
		relock = cs42l83_i2c_write(codec, CS42L83_TEST_KEY,
					   CS42L83_TEST_KEY_LOCK);
		if (relock < 0)
			codec_warn(codec, "failed to relock test key (%d)\n",
				   relock);
	}
	return ret;
}

static const struct cs8409_i2c_param cs42l83_hp_enable_seq[] = {
	{ CS42L83_TEST_KEY, CS42L83_TEST_KEY_UNLOCK },
	{ CS42L83_HS_CTL_UNDOC, 0x0030 },
	{ CS42L83_CLASSH_CTL, 0x0000 },
	{ CS42L83_TEST_KEY, CS42L83_TEST_KEY_LOCK },
};

void cs42l83_headset_enable_on(struct hda_codec *codec)
{
	if (cs42l83_write_test_seq(codec, cs42l83_hp_enable_seq,
				   ARRAY_SIZE(cs42l83_hp_enable_seq)) < 0)
		return;
	cs42l83_i2c_update_bits(codec, CS42L42_HP_CTL, 0x0c, 0x00);
}

static const struct cs8409_i2c_param cs42l83_hp_disable_seq[] = {
	{ CS42L83_TEST_KEY, CS42L83_TEST_KEY_UNLOCK },
	{ CS42L83_HS_CTL_UNDOC, 0x0010 },
	{ CS42L83_CLASSH_CTL, 0x0020 },
	{ CS42L83_TEST_KEY, CS42L83_TEST_KEY_LOCK },
};

void cs42l83_headset_enable_off(struct hda_codec *codec)
{
	cs42l83_i2c_update_bits(codec, CS42L42_HP_CTL, 0x0c, 0x0c);
	cs42l83_write_test_seq(codec, cs42l83_hp_disable_seq,
			       ARRAY_SIZE(cs42l83_hp_disable_seq));
}

void cs42l83_power_off_codec_output(struct hda_codec *codec)
{
	cs42l83_run_ops(codec, cs42l83_power_off_output_ops,
			ARRAY_SIZE(cs42l83_power_off_output_ops));
}

static void cs42l83_headset_mic_adc_unmutevol(struct hda_codec *codec,
					      int unmute)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return;
	if (unmute) {
		unsigned int mic_vol = min_t(unsigned int, apple->mic_vol, 109);
		unsigned int val = (apple->mic_mute || mic_vol == 0) ?
				   0x9f : ((unsigned int)(s8)((int)mic_vol - 97) & 0xff);

		cs42l83_i2c_update_bits(codec, CS42L42_ADC_CTL, 0x01,
					apple->mic_boost ? 0x01 : 0x00);
		cs42l83_i2c_write(codec, CS42L42_ADC_VOLUME, val);
	} else {
		cs42l83_i2c_write(codec, CS42L42_ADC_VOLUME, 0x0080);
	}
}

static struct cs8409_apple_cvt *
cs8409_apple_get_cvt(struct hda_codec *codec, hda_nid_t nid)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return NULL;
	switch (nid) {
	case CS8409_PIN_ASP1_OUT_A:
		return &apple->nid_0x02;
	case CS8409_PIN_ASP1_OUT_B:
		return &apple->nid_0x03;
	case CS8409_PIN_ASP2_OUT_A:
		return &apple->nid_0x0a;
	case CS8409_PIN_DMIC1:
		return &apple->nid_0x22;
	case CS8409_PIN_DMIC2:
		return &apple->nid_0x23;
	case CS8409_PIN_ASP2_IN_A:
		return &apple->nid_0x1a;
	default:
		break;
	}

	codec_err(codec, "unknown converter nid 0x%02x\n", nid);

	return NULL;
}

static void
cs8409_apple_really_update_stream_format(struct hda_codec *codec, hda_nid_t nid,
					 int update_format_id,
					 int update_stream_id,
					 unsigned int new_channel_id)
{
	struct cs8409_apple_cvt *papl;
	unsigned int ch;

	papl = cs8409_apple_get_cvt(codec, nid);
	if (!papl) {
		codec_err(codec, "bad converter nid 0x%02x\n", nid);
		return;
	}

	ch = (update_stream_id == 2) ? new_channel_id : 0;
	snd_hda_codec_setup_stream(codec, nid, papl->stream_tag, ch, papl->format_id);
	if (update_stream_id && papl->stream_tag)
		snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_CHANNEL_STREAMID,
				    (papl->stream_tag << 4) | ch);
	if (update_format_id && papl->format_id)
		snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_STREAM_FORMAT,
				    papl->format_id);
}

static void cs8409_apple_store_stream_format(struct hda_codec *codec,
					     hda_nid_t nid,
					     unsigned int stream_tag,
					     unsigned int format)
{
	struct cs8409_apple_cvt *papl = NULL;

	papl = cs8409_apple_get_cvt(codec, nid);
	if (papl) {
		papl->stream_tag = stream_tag;
		papl->format_id = format;
		codec_dbg(codec, "cache stream nid 0x%02x tag 0x%08x fmt 0x%08x\n",
			  nid, papl->stream_tag, papl->format_id);
	} else {
		codec_err(codec, "bad converter nid 0x%02x\n", nid);
	}
}

static void cs8409_apple_switch_input_src(struct hda_codec *codec)
{
	struct hda_gen_spec *spec = codec->spec;
	struct hda_input_mux *imux = &spec->input_mux;
	struct nid_path *path;
	int i, c, nums;

	nums = spec->num_adc_nids;
	for (c = 0; c < nums; c++) {
		for (i = 0; i < imux->num_items; i++) {
			path = snd_hda_get_path_from_idx(codec, spec->input_paths[i][c]);
			if (path) {
				hda_nid_t dbg_nid = (path->depth > 1) ? path->path[1] :
						    ((path->depth > 0) ? path->path[0] : 0);
				codec_dbg(codec, "input path nid 0x%02x %s\n", dbg_nid,
					  path->active ? "deactivate" : "activate");
				if (path->active)
					snd_hda_activate_path(codec, path, false, false);
				else
					snd_hda_activate_path(codec, path, true, false);
			}
		}
	}
}

void cs8409_apple_set_headset_input_src(struct hda_codec *codec, bool headset)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || apple->headset_mic_configured == headset)
		return;
	cs8409_apple_switch_input_src(codec);
	apple->headset_mic_configured = headset;
}

static int cs8409_apple_real_config(struct hda_codec *codec);
static void cs8409_apple_reset_and_clear(struct hda_codec *codec)
{
	cs8409_apple_afg_reset(codec);
	cs8409_i2c_reset_cache(codec);
	cs8409_apple_set_node_power(codec, codec->core.afg, AC_PWRST_D0);
}

static void cs8409_apple_init_nodes(struct hda_codec *codec)
{
	hda_nid_t nid;

	cs8409_apple_set_node_power(codec, CS8409_PIN_DMIC1, AC_PWRST_D0);
	cs8409_apple_set_node_power(codec, CS8409_PIN_DMIC1, AC_PWRST_D3);
	cs8409_apple_set_node_power(codec, CS8409_PIN_DMIC2, AC_PWRST_D0);
	cs8409_apple_set_node_power(codec, CS8409_PIN_DMIC2, AC_PWRST_D3);
	for (nid = CS8409_PIN_ASP1_TRANSMITTER_A; nid <= CS8409_PIN_DMIC2_IN; nid++)
		snd_hda_codec_write(codec, nid, 0,
				    AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
	snd_hda_codec_write(codec, CS8409_PIN_BEEP_GEN, 0,
			    AC_VERB_SET_BEEP_CONTROL, 0x00000000);
}

static void cs8409_apple_enable_i2c(struct hda_codec *codec)
{
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);
	cs8409_vendor_coef_get_locked(codec, CS8409_DEV_CFG1);
	cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG1, 0x9008);
	cs8409_vendor_coef_get_locked(codec, CS8409_DEV_CFG3);
	cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG3, 0x0080);
	cs8409_vendor_coef_get_locked(codec, CS8409_DEV_CFG3);
	cs8409_vendor_coef_get_locked(codec, CS8409_I2C_CTRL);
	cs8409_vendor_coef_set_locked(codec, CS8409_I2C_CTRL, 0x0010);
	cs8409_vendor_coef_get_locked(codec, CS8409_DEV_CFG1);
	cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG1, 0x9000);
}

static void cs8409_apple_init_vendor_coefs(struct hda_codec *codec)
{
	int coef_idx = 0x1a;

	cs8409_vendor_coef_get_locked(codec, CS8409_DEV_CFG1);
	cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG1, 0x9008);
	cs8409_vendor_coef_get_locked(codec, CS8409_DEV_CFG2);
	cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG2, 0x0000);
	cs8409_vendor_coef_set_locked(codec, ASP1_SYNC_CTRL, 0x0000);
	cs8409_vendor_coef_set_locked(codec, ASP2_SYNC_CTRL, 0x0000);
	cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG3, 0x0000);
	cs8409_vendor_coef_set_locked(codec, ASP1_A_TX_CTRL1, 0x8000);
	while (coef_idx <= 0x57) {
		cs8409_vendor_coef_set_locked(codec, coef_idx, 0x8000);
		coef_idx++;
	}

	cs8409_vendor_coef_set_locked(codec, CS8409_BEEP_CFG, 0x0000);
	cs8409_vendor_coef_set_locked(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0x0000);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP1_INTRN_STS, 0x001f);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_INTRN_STS, 0x001f);
	cs8409_vendor_coef_set_locked(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0x0000);
}

static const unsigned int cs42l83_irq_status_regs[] = {
	CS42L42_ADC_OVFL_STATUS,
	CS42L42_MIXER_STATUS,
	CS42L42_SRC_STATUS,
	CS42L42_ASP_RX_STATUS,
	CS42L42_ASP_TX_STATUS,
	CS42L42_SRCPL_INT_STATUS,
	CS42L42_VPMON_STATUS,
	CS42L42_PLL_LOCK_STATUS,
};

static void cs42l83_clear_irq_status_regs(struct hda_codec *codec,
					  bool read_codec_status)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(cs42l83_irq_status_regs); i++)
		cs42l83_i2c_read(codec, cs42l83_irq_status_regs[i]);
	if (read_codec_status)
		cs42l83_i2c_read(codec, CS42L42_CODEC_STATUS);
	cs42l83_i2c_read(codec, CS42L42_TSRS_PLUG_STATUS);
}

static int cs8409_i2c_write_unpaged_seq(struct hda_codec *codec, u8 i2c_addr,
					const struct cs8409_i2c_param *seq,
					size_t count)
{
	size_t i;
	int err;

	for (i = 0; i < count; i++) {
		err = cs8409_i2c_write_unpaged(codec, i2c_addr, seq[i].addr, seq[i].value);
		if (err < 0)
			return err;
		if (seq[i].delay)
			fsleep(seq[i].delay);
	}
	return 0;
}

static void cs8409_apple_read_speaker_id(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model = apple ? apple->model : NULL;
	int i, retval;

	if (!model)
		return;
	for (i = 0; i < ARRAY_SIZE(model->spk_id_gpio_masks); i++) {
		u8 mask = model->spk_id_gpio_masks[i];

		if (!mask)
			break;
		snd_hda_codec_write(codec, codec->core.afg, 0,
				    AC_VERB_SET_GPIO_MASK, mask);
		retval = snd_hda_codec_read(codec, codec->core.afg, 0,
					    AC_VERB_GET_GPIO_DATA, 0x00000000);
		codec_dbg(codec, "speaker id gpio mask 0x%x data 0x%08x\n",
			  mask, retval);
	}
}

static void cs8409_apple_enable_gpio_unsol(struct hda_codec *codec, int mask)
{
	snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, mask);
	snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DIRECTION, 0x00000000);
	snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_WAKE_MASK, 0x00000001);
	snd_hda_codec_write(codec, codec->core.afg, 0,
			    AC_VERB_SET_GPIO_UNSOLICITED_RSP_MASK, 0x00000001);
	snd_hda_codec_write(codec, codec->core.afg, 0,
			    CS8409_APPLE_VENDOR_VERB_7F0,
			    CS8409_APPLE_7F0_GPI_UR);
}

static void cs42l83_toggle_reset_gpio(struct hda_codec *codec, int mask)
{
	static const u32 gpio_data[2] = { 0x00000000, 0x00000002 };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(gpio_data); i++) {
		snd_hda_codec_write(codec, codec->core.afg, 0,
				    AC_VERB_SET_GPIO_DIRECTION, 0x00000002);
		snd_hda_codec_write(codec, codec->core.afg, 0,
				    AC_VERB_SET_GPIO_DATA, gpio_data[i]);
		snd_hda_codec_write(codec, codec->core.afg, 0,
				    AC_VERB_SET_GPIO_MASK, mask);
	}
}

static void cs42l83_reset(struct hda_codec *codec)
{
	cs8409_i2c_reset_cache(codec);
	cs42l83_clear_irq_status_regs(codec, true);
}

static int cs42l83_device_id(struct hda_codec *codec)
{
	int retval_dev;
	int retval_rev;

	retval_dev = cs42l83_i2c_read(codec, CS42L42_DEVID_AB);
	if (retval_dev < 0)
		return retval_dev;
	retval_rev = cs42l83_i2c_read(codec, CS42L42_REVID);
	if (retval_rev < 0)
		return retval_rev;

	return ((retval_dev & 0xff) << 16) | (retval_rev & 0xff);
}

static const struct cs42l83_op cs42l83_inithw_pre_ops[] = {
	CS42L83_OP_RW(CS42L42_PWR_CTL3, 0x22),
	CS42L83_OP_W(CS42L42_HS_CLAMP_DISABLE, 0x01),
	CS42L83_OP_W(CS42L42_TSRS_PLUG_INT_MASK, 0x0f),
	CS42L83_OP_RW(CS42L42_CODEC_INT_MASK, 0x03),
	CS42L83_OP_W(CS42L42_MIXER_ADC_VOL, 0x3f),
	CS42L83_OP_W(CS42L42_DAC_CTL1, 0x00),
	CS42L83_OP_W(CS42L42_HS_SWITCH_CTL, 0xa6),
	CS42L83_OP_W(CS42L42_ADC_OVFL_INT_MASK, 0x00),
	CS42L83_OP_W(CS42L42_MIXER_INT_MASK, 0x00),
	CS42L83_OP_W(CS42L42_SRC_INT_MASK, 0x00),
	CS42L83_OP_W(CS42L42_ASP_RX_INT_MASK, 0x00),
	CS42L83_OP_W(CS42L42_ASP_TX_INT_MASK, 0x00),
	CS42L83_OP_RW(CS42L42_SRCPL_INT_MASK, 0x1a),
	CS42L83_OP_W(CS42L42_VPMON_INT_MASK, 0x00),
	CS42L83_OP_W(CS42L42_PLL_LOCK_INT_MASK, 0x00),
};

static void cs42l83_inithw(struct hda_codec *codec)
{
	cs42l83_run_ops(codec, cs42l83_inithw_pre_ops,
			ARRAY_SIZE(cs42l83_inithw_pre_ops));
	cs42l83_clear_irq_status_regs(codec, true);
	cs42l83_i2c_read(codec, CS42L42_PWR_CTL1);
	cs42l83_i2c_write(codec, CS42L42_PWR_CTL1, 0x00fe);
	cs8409_apple_mute_hp(codec);
	cs42l83_i2c_read(codec, CS42L42_MIC_DET_CTL1);
	cs42l83_i2c_write(codec, CS42L42_MIC_DET_CTL1, 0x009f);
}

static void cs8409_apple_setup_amp_gpio(struct hda_codec *codec,
					const struct cs8409_apple_model *model)
{
	if (!model || !model->amp_gpio_mask)
		return;
	snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DIRECTION,
			    model->amp_gpio_dir);
	snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DATA,
			    model->amp_gpio_data);
	snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK,
			    model->amp_gpio_mask);
}

static const struct cs8409_i2c_param tas5764_reset_seq[] = {
	{ TAS5764_POWER_CTRL, 0x00fc },
	{ TAS5764_DIGITAL_CTRL, 0x0004 },
	{ TAS5764_VOL_CTRL, 0x0080 },
	{ TAS5764_CH_VOL, 0x00cf },
	{ TAS5764_ANALOG_CTRL, 0x0051 },
	{ TAS5764_FAULT_CFG, 0x0000 },
	{ TAS5764_DIGITAL_CLIP1, 0x00ff },
	{ TAS5764_DIGITAL_CLIP2, 0x00fc },
	{ TAS5764_REG_13, 0x0000 },
	{ TAS5764_REG_14, 0x0002 },
};

static void cs8409_apple_amps_reset(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model = apple ? apple->model : NULL;
	int i;

	if (!model)
		return;
	switch (model->amp_type) {
	case CS8409_APPLE_AMP_MAX98706:
		for (i = 0; i < ARRAY_SIZE(model->amp_addrs); i++) {
			cs8409_apple_setup_amp_gpio(codec, model);
			cs8409_i2c_write_unpaged(codec, model->amp_addrs[i],
						 MAX98706_RESET_CTRL, 0x0001);
		}
		break;
	case CS8409_APPLE_AMP_SSM3515:
		for (i = 0; i < ARRAY_SIZE(model->amp_addrs); i++)
			cs8409_i2c_write_unpaged(codec, model->amp_addrs[i],
						 SSM3515_PWR_CTRL, 0x0083);
		break;
	case CS8409_APPLE_AMP_TAS5764:
		for (i = 0; i < ARRAY_SIZE(model->amp_addrs); i++) {
			cs8409_apple_setup_amp_gpio(codec, model);
			cs8409_i2c_write_unpaged_seq(codec, model->amp_addrs[i],
						     tas5764_reset_seq,
						     ARRAY_SIZE(tas5764_reset_seq));
		}
		break;
	}
}

static void cs42l83_mic_detect(struct hda_codec *codec)
{
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);
	cs42l83_i2c_read(codec, CS42L42_MIC_DET_CTL1);
	cs42l83_i2c_write(codec, CS42L42_MIC_DET_CTL1, 0x009f);
}

static void cs42l83_tip_sense(struct hda_codec *codec, int invert)
{
	cs42l83_i2c_read(codec, CS42L42_TIPSENSE_CTL);
	if (invert)
		cs42l83_i2c_write(codec, CS42L42_TIPSENSE_CTL, 0x00e0);
	else
		cs42l83_i2c_write(codec, CS42L42_TIPSENSE_CTL, 0x00c0);
}

static void cs8409_apple_tdm_in_use(struct hda_codec *codec)
{
	int coef_ret;
	int coef_idx;

	for (coef_idx = ASP1_A_TX_CTRL1; coef_idx <= 0x57; coef_idx++) {
		coef_ret = cs8409_vendor_coef_get_locked(codec, coef_idx);
		if (coef_ret >= 0 && (short)coef_ret >= 0)
			return;
	}
}

static int cs42l83_headphone_sense(struct hda_codec *codec)
{
	int retval = 0;

	retval = cs42l83_i2c_read(codec, CS42L42_DET_STATUS1);
	codec_dbg(codec, "headphone sense 0x%04x\n", retval);

	return retval;
}

static bool cs42l83_is_headphone_plugged(struct hda_codec *codec)
{
	int retval = cs42l83_headphone_sense(codec);

	if (retval < 0 || !(retval & 0x80))
		return false;

	return true;
}

static int cs8409_apple_read_gpio_status(struct hda_codec *codec)
{
	int retval;

	retval = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DATA, 0x00000000);
	codec_dbg(codec, "gpio status 0x%x\n", retval);

	return retval;
}

static void cs8409_apple_intmic_format_setup_enable(struct hda_codec *codec, bool powered_down)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model = apple ? apple->model : NULL;

	if (!model)
		return;
	if (powered_down)
		cs8409_apple_set_node_power(codec, model->intmic_adc_nid, AC_PWRST_D0);
	cs8409_apple_really_update_stream_format(codec, model->intmic_adc_nid, 1, 1, 0);
	if (powered_down)
		cs8409_apple_set_node_power(codec, model->intmic_adc_nid, AC_PWRST_D3);
	cs8409_vendor_coef_update(codec, CS8409_DMIC_CFG,
				  model->reg9_intmic_dmic_mo,
				  model->reg9_intmic_dmic_mo);
	snd_hda_codec_write(codec, model->intmic_adc_nid, 0, AC_VERB_SET_CONNECT_SEL, 0x00000000);
}

static void cs8409_apple_amp_update(struct hda_codec *codec, hda_nid_t nid,
				    u8 mask, u8 val)
{
	static const u16 get_flags[2] = { 0x2000, 0x0000 };
	static const u16 set_flags[2] = { 0x6000, 0x5000 };
	unsigned int i, retgain;

	for (i = 0; i < ARRAY_SIZE(get_flags); i++) {
		retgain = snd_hda_codec_read(codec, nid, 0,
					     AC_VERB_GET_AMP_GAIN_MUTE,
					     get_flags[i]);
		if (retgain != (unsigned int)-1)
			snd_hda_codec_write(codec, nid, 0,
					    AC_VERB_SET_AMP_GAIN_MUTE,
					    (retgain & 0xffU & ~(unsigned int)mask) |
					    (val & mask) | set_flags[i]);
	}
}

static void cs8409_apple_volume_set(struct hda_codec *codec, hda_nid_t nid, u8 volume)
{
	cs8409_apple_amp_update(codec, nid, 0x7f, volume);
}

static void cs8409_apple_volume_mute(struct hda_codec *codec, hda_nid_t nid)
{
	cs8409_apple_amp_update(codec, nid, 0x80, 0x80);
}

static void cs8409_apple_volume_unmute(struct hda_codec *codec, hda_nid_t nid)
{
	cs8409_apple_amp_update(codec, nid, 0x80, 0x00);
}

static void cs8409_apple_dmic_stream_on(struct hda_codec *codec, hda_nid_t pin_nid,
					u16 reg82_scl)
{
	cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL,
				  reg82_scl, reg82_scl);
	snd_hda_codec_write(codec, pin_nid, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000020);
}

static void cs8409_apple_dmic_format_disable(struct hda_codec *codec, hda_nid_t adc_nid,
					     hda_nid_t pin_nid, u16 reg82_scl)
{
	cs8409_apple_set_node_power(codec, adc_nid, AC_PWRST_D0);
	snd_hda_codec_write(codec, adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
	cs8409_apple_set_node_power(codec, adc_nid, AC_PWRST_D3);
	snd_hda_codec_write(codec, adc_nid, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000);
	cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, reg82_scl, 0);
	snd_hda_codec_write(codec, pin_nid, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
}

static void cs8409_apple_dmic_stream_off(struct hda_codec *codec, hda_nid_t adc_nid)
{
	cs8409_apple_set_node_power(codec, adc_nid, AC_PWRST_D0);
	snd_hda_codec_write(codec, adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
	cs8409_apple_set_node_power(codec, adc_nid, AC_PWRST_D3);
}

static void cs8409_apple_dmic_stream_conn_off(struct hda_codec *codec, hda_nid_t adc_nid,
					      bool set_proc_state, u16 dmic_mask,
					      u16 dmic_val)
{
	if (set_proc_state)
		snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0,
				    AC_VERB_SET_PROC_STATE, 0x00000001);
	cs8409_apple_dmic_stream_off(codec, adc_nid);
	cs8409_vendor_coef_update(codec, CS8409_DMIC_CFG, dmic_mask, dmic_val);
}

static void cs8409_apple_dmic_amp_default(struct hda_codec *codec, hda_nid_t adc_nid, bool mute)
{
	unsigned int val = mute ? 0x00b3 : 0x0033;

	snd_hda_codec_write(codec, adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00006000 | val);
	snd_hda_codec_write(codec, adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00005000 | val);
}

static void cs8409_apple_intmic_volume_setup(struct hda_codec *codec, u8 volume)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model = apple ? apple->model : NULL;

	if (!model)
		return;
	cs8409_apple_volume_set(codec, model->intmic_adc_nid, volume);
	cs8409_apple_volume_mute(codec, model->intmic_adc_nid);
	cs8409_apple_volume_set(codec, model->intmic_nid, volume);
}

static void cs8409_apple_linein_volume_setup(struct hda_codec *codec, u8 volume)
{
	unsigned int retgain;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model = apple ? apple->model : NULL;

	if (!model)
		return;
	retgain = snd_hda_codec_read(codec, model->linein_amp_nid, 0,
				     AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000);
	if (retgain != (unsigned int)-1)
		snd_hda_codec_write(codec, model->linein_amp_nid, 0,
				    AC_VERB_SET_AMP_GAIN_MUTE, 0x000060a7);
	retgain = snd_hda_codec_read(codec, model->linein_amp_nid, 0,
				     AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000);
	if (retgain != (unsigned int)-1)
		snd_hda_codec_write(codec, model->linein_amp_nid, 0,
				    AC_VERB_SET_AMP_GAIN_MUTE,
				    (retgain & 0x80) | (volume & 0x7f) | 0x5000);
	cs8409_apple_volume_mute(codec, model->linein_amp_nid);
	snd_hda_codec_write(codec, model->linein_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00006000);
	snd_hda_codec_write(codec, model->linein_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00005000);
}

static void cs8409_apple_setup_tdm_sample_rate(struct hda_codec *codec)
{
	cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0380 | 0x0200, 0x0200);
	cs8409_vendor_coef_update(codec, CS8409_ASP1_CLK_CTRL3, 0x0007 | 0x0001, 0x0001);
	cs8409_vendor_coef_update(codec, CS8409_ASP1_CLK_CTRL2, 0x01ff | 0x08ff, 0x08ff);
}

static void cs8409_apple_setup_tdm_proper_amps12(struct hda_codec *codec)
{
	int ret_coef0 = 0;

	cs8409_vendor_coef_get_locked(codec, ASP1_A_TX_CTRL1);
	cs8409_vendor_coef_set_locked(codec, ASP1_A_TX_CTRL1, 0x0800);
	cs8409_vendor_coef_get_locked(codec, ASP1_A_TX_CTRL2);
	cs8409_vendor_coef_set_locked(codec, ASP1_A_TX_CTRL2, 0x0820);
	ret_coef0 = cs8409_vendor_coef_get_locked(codec, CS8409_DEV_CFG1);
	cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG1, 0xb000);
	cs8409_vendor_coef_get_locked(codec, CS8409_ASP1_CLK_CTRL2);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP1_CLK_CTRL2, 0x08ff);
	if (ret_coef0 >= 0)
		cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG1, ret_coef0);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP1_CLK_CTRL1, 0x8000);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP1_CLK_CTRL3, 0x0001);
	cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0x5400, 0x5400);
	cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG3, 0x0280);
	cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0020, 0x0020);
	cs8409_apple_tdm_in_use(codec);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP1_INTRN_STS, 0x001f);
	cs8409_vendor_coef_update(codec, CS8409_ASP_UNS_RESP_MASK, 0x400f, 0x400f);
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0,
			    CS8409_APPLE_VENDOR_VERB_7F0,
			    CS8409_APPLE_7F0_ASP_ON);
}

static void cs8409_apple_setup_tdm_amps12(struct hda_codec *codec, int setrate, int nullformat)
{
	if (nullformat) {
		snd_hda_codec_write(codec, CS8409_PIN_ASP1_OUT_A, 0,
				    AC_VERB_SET_STREAM_FORMAT,
				    CS8409_APPLE_FMT_44K1_24B_4CH);
		snd_hda_codec_write(codec, CS8409_PIN_ASP1_OUT_A, 0,
				    AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
	} else {
		cs8409_apple_really_update_stream_format(codec,
							 CS8409_PIN_ASP1_OUT_A,
							 1, 2, 0);
	}

	cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0, 0);
	if (setrate)
		cs8409_apple_setup_tdm_sample_rate(codec);
	cs8409_apple_setup_tdm_proper_amps12(codec);
	snd_hda_codec_read(codec, CS8409_PIN_ASP1_TRANSMITTER_A, 0,
			   AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000);
	snd_hda_codec_write(codec, CS8409_PIN_ASP1_TRANSMITTER_A, 0,
			    AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000040);
}

static void cs8409_apple_setup_amp_max98706(struct hda_codec *codec, u8 amp_address,
					    unsigned int amp_volume, unsigned int channel);
static void cs8409_apple_setup_amp_ssm3515(struct hda_codec *codec, u8 amp_address,
					   unsigned int amp_volume, unsigned int channel);
static void cs8409_apple_setup_amp_tas5764(struct hda_codec *codec, u8 amp_address,
					   unsigned int amp_volume, unsigned int channel,
					   int amp_enable);
static void cs8409_apple_setup_amp_pair(struct hda_codec *codec, unsigned int pair_idx,
					int amps_enable)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model = apple ? apple->model : NULL;
	u8 addr0, addr1;
	unsigned int ch0 = pair_idx;
	unsigned int ch1 = pair_idx + 2;

	if (!apple || !model || pair_idx >= 2)
		return;
	addr0 = model->amp_addrs[pair_idx * 2];
	addr1 = model->amp_addrs[pair_idx * 2 + 1];
	switch (model->amp_type) {
	case CS8409_APPLE_AMP_MAX98706:
		cs8409_apple_setup_amp_max98706(codec, addr0, 0x01, ch0);
		cs8409_apple_setup_amp_max98706(codec, addr1, 0x01, ch1);
		break;
	case CS8409_APPLE_AMP_SSM3515:
		cs8409_apple_setup_amp_ssm3515(codec, addr0, 0x48, ch0);
		cs8409_apple_setup_amp_ssm3515(codec, addr1, 0x48, ch1);
		break;
	case CS8409_APPLE_AMP_TAS5764: {
		unsigned int vol = apple->spk_mute[pair_idx] ? 0x00 : apple->spk_vol[pair_idx];

		cs8409_apple_setup_amp_tas5764(codec, addr0, vol, ch0, amps_enable);
		cs8409_apple_setup_amp_tas5764(codec, addr1, vol, ch1, amps_enable);
		break;
	}
	}
}

static void cs8409_apple_setup_tdm_proper_amps34(struct hda_codec *codec)
{
	cs8409_vendor_coef_get_locked(codec, ASP1_B_TX_CTRL1);
	cs8409_vendor_coef_set_locked(codec, ASP1_B_TX_CTRL1, 0x0840);
	cs8409_vendor_coef_get_locked(codec, ASP1_B_TX_CTRL2);
	cs8409_vendor_coef_set_locked(codec, ASP1_B_TX_CTRL2, 0x0860);
	cs8409_apple_tdm_in_use(codec);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP1_INTRN_STS, 0x001f);
	cs8409_vendor_coef_update(codec, CS8409_ASP_UNS_RESP_MASK, 0x400f, 0x400f);
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0,
			    CS8409_APPLE_VENDOR_VERB_7F0,
			    CS8409_APPLE_7F0_ASP_ON);
}

static void cs8409_apple_setup_tdm_amps34(struct hda_codec *codec, int nullformat)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (nullformat) {
		snd_hda_codec_write(codec, CS8409_PIN_ASP1_OUT_B, 0,
				    AC_VERB_SET_STREAM_FORMAT,
				    CS8409_APPLE_FMT_44K1_24B_4CH);
		snd_hda_codec_write(codec, CS8409_PIN_ASP1_OUT_B, 0,
				    AC_VERB_SET_CHANNEL_STREAMID, 0x00000002);
	} else {
		if (!apple)
			return;
		codec_dbg(codec, "tdm amps34 stream channels %d\n",
			  apple->stream_channels);
		if (apple->stream_channels == 2)
			cs8409_apple_really_update_stream_format(codec,
								 CS8409_PIN_ASP1_OUT_B,
								 1, 2, 0);
		else
			cs8409_apple_really_update_stream_format(codec,
								 CS8409_PIN_ASP1_OUT_B,
								 1, 2, 2);
	}

	cs8409_apple_setup_tdm_proper_amps34(codec);
	snd_hda_codec_read(codec, CS8409_PIN_ASP1_TRANSMITTER_B, 0,
			   AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000);
	snd_hda_codec_write(codec, CS8409_PIN_ASP1_TRANSMITTER_B, 0,
			    AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000040);
}

static const struct cs8409_i2c_param max98706_pre_setup_seq[] = {
	{ MAX98706_SW_RESET, 0x0001 },
	{ MAX98706_PCM_MODE, 0x0008 },
	{ MAX98706_PCM_CFG, 0x00e4 },
};

static const struct cs8409_i2c_param max98706_mid_setup_seq[] = {
	{ MAX98706_SPK_GAIN, 0x0005 },
	{ MAX98706_REG_4A, 0x0021 },
	{ MAX98706_REG_4D, 0x0007 },
	{ MAX98706_REG_55, 0x0034 },
};

static const struct cs8409_i2c_param max98706_post_setup_seq[] = {
	{ MAX98706_PCM_CLK, 0x0007 },
	{ MAX98706_REG_09, 0x003f },
	{ MAX98706_REG_0A, 0x007f },
	{ MAX98706_REG_0F, 0x000e },
};

static void cs8409_apple_setup_amp_max98706(struct hda_codec *codec, u8 amp_address,
					    unsigned int amp_volume, unsigned int channel)
{
	int err;

	if (WARN_ON_ONCE(channel >= 8))
		return;
	err = cs8409_i2c_write_unpaged_seq(codec, amp_address, max98706_pre_setup_seq,
					   ARRAY_SIZE(max98706_pre_setup_seq));
	if (err < 0)
		return;
	err = cs8409_i2c_write_unpaged(codec, amp_address, MAX98706_PCM_RX_EN, BIT(channel));
	if (err < 0)
		return;
	err = cs8409_i2c_write_unpaged(codec, amp_address, MAX98706_PCM_TX_EN, 0x0000);
	if (err < 0)
		return;
	err = cs8409_i2c_write_unpaged(codec, amp_address, MAX98706_PCM_RX_SRC, channel);
	if (err < 0)
		return;
	err = cs8409_i2c_write_unpaged(codec, amp_address, MAX98706_PCM_TX_SRC, 0x0000);
	if (err < 0)
		return;
	err = cs8409_i2c_write_unpaged(codec, amp_address, MAX98706_SPK_VOL, amp_volume);
	if (err < 0)
		return;
	err = cs8409_i2c_write_unpaged_seq(codec, amp_address, max98706_mid_setup_seq,
					   ARRAY_SIZE(max98706_mid_setup_seq));
	if (err < 0)
		return;
	cs8409_i2c_read_unpaged(codec, amp_address, MAX98706_PCM_CLK);
	err = cs8409_i2c_write_unpaged_seq(codec, amp_address, max98706_post_setup_seq,
					   ARRAY_SIZE(max98706_post_setup_seq));
	if (err < 0)
		return;
	cs8409_i2c_write_unpaged(codec, amp_address, MAX98706_GLOBAL_EN, 0x0001);
}

static void cs8409_apple_setup_amp_ssm3515(struct hda_codec *codec, u8 amp_address,
					   unsigned int amp_volume, unsigned int channel)
{
	int err;

	err = cs8409_i2c_write_unpaged(codec, amp_address, SSM3515_SAI_CTRL2, channel);
	if (err < 0)
		return;
	err = cs8409_i2c_write_unpaged(codec, amp_address, SSM3515_GEC_CTRL, 0x0011);
	if (err < 0)
		return;
	err = cs8409_i2c_write_unpaged(codec, amp_address, SSM3515_DAC_VOL, amp_volume);
	if (err < 0)
		return;
	err = cs8409_i2c_write_unpaged(codec, amp_address, SSM3515_SAI_CTRL1, 0x0051);
	if (err < 0)
		return;
	cs8409_i2c_read_unpaged(codec, amp_address, SSM3515_DAC_CTRL);
	err = cs8409_i2c_write_unpaged(codec, amp_address, SSM3515_DAC_CTRL, 0x0032);
	if (err < 0)
		return;
	cs8409_i2c_read_unpaged(codec, amp_address, SSM3515_DAC_CTRL);
	err = cs8409_i2c_write_unpaged(codec, amp_address, SSM3515_DAC_CTRL, 0x0032);
	if (err < 0)
		return;
	cs8409_i2c_write_unpaged(codec, amp_address, SSM3515_PWR_CTRL, 0x0000);
}

static void cs8409_apple_setup_amp_tas5764(struct hda_codec *codec, u8 amp_address,
					   unsigned int amp_volume, unsigned int channel,
					   int amp_enable)
{
	int err;

	cs8409_i2c_read_unpaged(codec, amp_address, TAS5764_DIGITAL_CTRL);
	err = cs8409_i2c_write_unpaged(codec, amp_address, TAS5764_DIGITAL_CTRL, 0x0044);
	if (err < 0)
		return;
	cs8409_i2c_read_unpaged(codec, amp_address, TAS5764_VOL_CTRL);
	err = cs8409_i2c_write_unpaged(codec, amp_address, TAS5764_VOL_CTRL, 0x0080 | channel);
	if (err < 0)
		return;
	cs8409_i2c_read_unpaged(codec, amp_address, TAS5764_ANALOG_CTRL);
	err = cs8409_i2c_write_unpaged(codec, amp_address, TAS5764_ANALOG_CTRL, 0x0055);
	if (err < 0)
		return;
	cs8409_i2c_read_unpaged(codec, amp_address, TAS5764_FAULT_CFG);
	err = cs8409_i2c_write_unpaged(codec, amp_address, TAS5764_FAULT_CFG, 0x0018);
	if (err < 0)
		return;
	err = cs8409_i2c_write_unpaged(codec, amp_address, TAS5764_CH_VOL, amp_volume);
	if (err < 0)
		return;
	cs8409_i2c_read_unpaged(codec, amp_address, TAS5764_REG_13);
	err = cs8409_i2c_write_unpaged(codec, amp_address, TAS5764_REG_13, 0x0000);
	if (err < 0)
		return;
	cs8409_i2c_read_unpaged(codec, amp_address, TAS5764_DIGITAL_CTRL);
	err = cs8409_i2c_write_unpaged(codec, amp_address, TAS5764_DIGITAL_CTRL, 0x0044);
	if (err < 0)
		return;
	if (amp_enable) {
		cs8409_i2c_read_unpaged(codec, amp_address, TAS5764_POWER_CTRL);
		cs8409_i2c_write_unpaged(codec, amp_address, TAS5764_POWER_CTRL, 0x00fd);
	}
}

static void cs8409_apple_sync_converters(struct hda_codec *codec, bool enable,
					 bool nullformat)
{
	unsigned int conv2, conv3;

	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);
	conv2 = snd_hda_codec_read(codec, CS8409_PIN_ASP1_OUT_A, 0,
				   AC_VERB_GET_CONV, 0);
	snd_hda_codec_write(codec, CS8409_PIN_ASP1_OUT_A, 0,
			    AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
	cs8409_vendor_coef_set_locked(codec, ASP1_SYNC_CTRL, enable ? 0x0001 : 0x0002);
	conv3 = snd_hda_codec_read(codec, CS8409_PIN_ASP1_OUT_B, 0,
				   AC_VERB_GET_CONV, 0);
	snd_hda_codec_write(codec, CS8409_PIN_ASP1_OUT_B, 0,
			    AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
	cs8409_vendor_coef_set_locked(codec, ASP1_SYNC_CTRL, enable ? 0x0003 : 0x0000);
	if (!enable) {
		cs8409_vendor_coef_get_locked(codec, ASP1_SYNC_CTRL);
		cs8409_vendor_coef_get_locked(codec, ASP2_SYNC_CTRL);
		cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG2, 0x0220);
	}

	if (nullformat) {
		snd_hda_codec_write(codec, CS8409_PIN_ASP1_OUT_A, 0,
				    AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
		snd_hda_codec_write(codec, CS8409_PIN_ASP1_OUT_B, 0,
				    AC_VERB_SET_CHANNEL_STREAMID,
				    enable ? 0x00000002 : 0x00000000);
	} else {
		if (conv2 != (unsigned int)-1)
			snd_hda_codec_write(codec, CS8409_PIN_ASP1_OUT_A, 0,
					    AC_VERB_SET_CHANNEL_STREAMID,
					    conv2 & 0xff);
		if (conv3 != (unsigned int)-1)
			snd_hda_codec_write(codec, CS8409_PIN_ASP1_OUT_B, 0,
					    AC_VERB_SET_CHANNEL_STREAMID,
					    conv3 & 0xff);
	}
}

static void cs8409_apple_disable_amp_max98706(struct hda_codec *codec, u8 amp_address);
static void cs8409_apple_disable_amp_ssm3515(struct hda_codec *codec, u8 amp_address);
static void cs8409_apple_disable_amp_tas5764(struct hda_codec *codec, u8 amp_address);
static void cs8409_apple_disable_amp_pair(struct hda_codec *codec, unsigned int pair_idx)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model = apple ? apple->model : NULL;
	u8 addr0, addr1;

	if (!apple || !model || pair_idx >= 2)
		return;
	addr0 = model->amp_addrs[pair_idx * 2];
	addr1 = model->amp_addrs[pair_idx * 2 + 1];
	switch (model->amp_type) {
	case CS8409_APPLE_AMP_MAX98706:
		cs8409_apple_disable_amp_max98706(codec, addr0);
		cs8409_apple_disable_amp_max98706(codec, addr1);
		break;
	case CS8409_APPLE_AMP_SSM3515:
		cs8409_apple_disable_amp_ssm3515(codec, addr0);
		cs8409_apple_disable_amp_ssm3515(codec, addr1);
		break;
	case CS8409_APPLE_AMP_TAS5764:
		cs8409_apple_disable_amp_tas5764(codec, addr0);
		cs8409_apple_disable_amp_tas5764(codec, addr1);
		break;
	}
}

static void cs8409_apple_disable_tdm_proper_amps12(struct hda_codec *codec)
{
	cs8409_vendor_coef_get_locked(codec, ASP1_A_TX_CTRL1);
	cs8409_vendor_coef_set_locked(codec, ASP1_A_TX_CTRL1, 0x8800);
	cs8409_vendor_coef_get_locked(codec, ASP1_A_TX_CTRL2);
	cs8409_vendor_coef_set_locked(codec, ASP1_A_TX_CTRL2, 0x8820);
	cs8409_apple_tdm_in_use(codec);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP1_INTRN_STS, 0x001f);
	cs8409_vendor_coef_update(codec, CS8409_ASP_UNS_RESP_MASK, 0, 0);
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0,
			    CS8409_APPLE_VENDOR_VERB_7F0,
			    CS8409_APPLE_7F0_ASP_ON);
}

static void cs8409_apple_disable_tdm_stream(struct hda_codec *codec, hda_nid_t conv_nid,
					    hda_nid_t pin_nid)
{
	snd_hda_codec_write(codec, conv_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
	snd_hda_codec_write(codec, conv_nid, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000);
	snd_hda_codec_read(codec, pin_nid, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000);
	snd_hda_codec_write(codec, pin_nid, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
}

static void cs8409_apple_disable_tdm_amps12(struct hda_codec *codec)
{
	cs8409_apple_disable_tdm_proper_amps12(codec);
	cs8409_apple_disable_tdm_stream(codec, CS8409_PIN_ASP1_OUT_A,
					CS8409_PIN_ASP1_TRANSMITTER_A);
}

static void cs8409_apple_disable_tdm_proper_amps34(struct hda_codec *codec)
{
	cs8409_vendor_coef_get_locked(codec, ASP1_B_TX_CTRL1);
	cs8409_vendor_coef_set_locked(codec, ASP1_B_TX_CTRL1, 0x8840);
	cs8409_vendor_coef_get_locked(codec, ASP1_B_TX_CTRL2);
	cs8409_vendor_coef_set_locked(codec, ASP1_B_TX_CTRL2, 0x8860);
	cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0x5400, 0x0000);
	cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0020, 0);
	cs8409_apple_tdm_in_use(codec);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP_UNS_RESP_MASK, 0x0000);
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0,
			    CS8409_APPLE_VENDOR_VERB_7F0,
			    CS8409_APPLE_7F0_OFF);
}

static void cs8409_apple_disable_tdm_amps34(struct hda_codec *codec)
{
	cs8409_apple_disable_tdm_proper_amps34(codec);
	cs8409_apple_disable_tdm_stream(codec, CS8409_PIN_ASP1_OUT_B,
					CS8409_PIN_ASP1_TRANSMITTER_B);
}

static void cs8409_apple_disable_amp_max98706(struct hda_codec *codec, u8 amp_address)
{
	cs8409_i2c_write_unpaged(codec, amp_address, MAX98706_GLOBAL_EN, 0x0000);
	cs8409_i2c_read_unpaged(codec, amp_address, MAX98706_IRQ_STATUS);
	cs8409_i2c_read_unpaged(codec, amp_address, MAX98706_IRQ_STATE);
	cs8409_i2c_read_unpaged(codec, amp_address, MAX98706_IRQ_CLEAR);
}

static void cs8409_apple_disable_amp_ssm3515(struct hda_codec *codec, u8 amp_address)
{
	cs8409_i2c_write_unpaged(codec, amp_address, SSM3515_PWR_CTRL, 0x0001);
}

static void cs8409_apple_disable_amp_tas5764(struct hda_codec *codec, u8 amp_address)
{
	cs8409_i2c_read_unpaged(codec, amp_address, TAS5764_POWER_CTRL);
	cs8409_i2c_write_unpaged(codec, amp_address, TAS5764_POWER_CTRL, 0x00fc);
}

static void cs8409_apple_inputs_set_power(struct hda_codec *codec, unsigned int power_state)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || !apple->model)
		return;
	cs8409_apple_set_node_power(codec, apple->model->intmic_adc_nid, power_state);
	cs8409_apple_set_node_power(codec, apple->model->linein_amp_nid, power_state);
}

static void cs8409_apple_plugin_handle_detect(struct hda_codec *codec);
static void cs8409_apple_headset_amp_format_setup_disable(struct hda_codec *codec, int full);
static void cs42l83_headset_amp_format_setup(struct hda_codec *codec, int set_stream_id, int full);
static void
cs8409_apple_external_device_unsolicited_response(struct hda_codec *codec,
						  int skipcheck,
						  int perform);
static void cs8409_apple_plugin_complete_detect(struct hda_codec *codec, int unplug);
static void cs8409_apple_intmic_linein_disable(struct hda_codec *codec);
static void cs42l83_headset_play_setup_on(struct hda_codec *codec);
static void cs42l83_headset_mic_format_setup_enable(struct hda_codec *codec,
						    int nullformat, int full);
static void cs8409_apple_check_status(struct hda_codec *codec, int msleeptim, int trycount);
static int cs8409_apple_wait_for_interrupt(struct hda_codec *codec, int msleeptim, int trycount);
static void cs8409_apple_headplay_real(struct hda_codec *codec, bool enable_output);
static void cs8409_apple_headcapture_real(struct hda_codec *codec);
static int cs8409_apple_boot_setup_real(struct hda_codec *codec)
{
	int headset_on_boot = 0, retval;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model;

	if (!apple || !apple->model)
		return -ENODEV;
	model = apple->model;
	cs8409_apple_reset_and_clear(codec);
	cs8409_apple_init_nodes(codec);
	cs8409_apple_set_node_power(codec, codec->core.afg, AC_PWRST_D0);
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);
	cs8409_apple_init_vendor_coefs(codec);
	cs8409_apple_read_speaker_id(codec);
	cs8409_apple_enable_i2c(codec);
	cs8409_apple_enable_gpio_unsol(codec, model->gpio_ur_mask);
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);
	cs42l83_toggle_reset_gpio(codec, model->cs42l83_reset_mask);
	cs42l83_reset(codec);
	cs42l83_toggle_reset_gpio(codec, model->cs42l83_reset_mask);
	retval = cs42l83_device_id(codec);
	if (retval < 0)
		codec_warn(codec, "cs42l83 device id read failed (%d)\n",
			   retval);
	else
		codec_dbg(codec, "cs42l83 device id 0x%06x\n", retval);
	cs42l83_inithw(codec);
	cs8409_apple_amps_reset(codec);
	retval = cs8409_apple_read_gpio_status(codec);
	cs42l83_mic_detect(codec);
	cs42l83_tip_sense(codec, model->tip_sense_invert);
	cs42l83_det_int1_setup(codec, true);
	retval = cs42l83_headphone_sense(codec);
	codec_dbg(codec, "boot headphone sense 0x%x (%s)\n", retval,
		  (retval >= 0 && (retval & 0x80)) ? "plugged" : "unplugged");
	if (retval >= 0 && (retval & 0x80))
		headset_on_boot = 1;
	cs8409_apple_store_stream_format(codec, model->intmic_adc_nid, 0,
					 CS8409_APPLE_FMT_44K1_24B_2CH);
	cs8409_apple_intmic_format_setup_enable(codec, true);
	cs8409_apple_intmic_volume_setup(codec, 0x27);
	cs8409_apple_dmic_stream_on(codec, model->intmic_nid, model->reg82_intmic_dmic_scl);
	cs8409_apple_really_update_stream_format(codec, model->intmic_adc_nid, 1, 0, 0);
	cs8409_apple_linein_volume_setup(codec, 0x27);
	cs8409_apple_dmic_format_disable(codec, model->linein_amp_nid, model->linein_nid,
					 model->reg82_linein_dmic_scl);
	cs8409_apple_dmic_stream_conn_off(codec, model->intmic_adc_nid, true, 0x0000, 0x0000);
	cs8409_apple_dmic_stream_conn_off(codec, model->linein_amp_nid, false, 0x0000, 0x0000);
	cs8409_apple_dmic_stream_off(codec, model->intmic_adc_nid);
	cs8409_apple_dmic_stream_off(codec, model->linein_amp_nid);
	cs8409_apple_dmic_amp_default(codec, model->intmic_adc_nid, true);
	cs8409_apple_dmic_amp_default(codec, model->linein_amp_nid, true);
	cs8409_apple_dmic_amp_default(codec, model->intmic_adc_nid, false);
	cs8409_apple_dmic_amp_default(codec, model->linein_amp_nid, false);
	if (headset_on_boot) {
		cs42l83_headset_amp_format_setup(codec, 0, 0);
		cs42l83_headset_play_setup_on(codec);
		cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_EN, 0x0000);
		cs42l83_run_ops(codec, cs42l83_power_off_ops,
				ARRAY_SIZE(cs42l83_power_off_ops));
		cs8409_apple_headset_amp_format_setup_disable(codec, 1);
		cs42l83_headset_amp_format_setup(codec, 0, 1);
		cs42l83_headset_amp_format_setup(codec, 1, 0);
		cs42l83_headset_play_setup_on(codec);
		retval = cs42l83_headphone_sense(codec);
		if (retval >= 0 && (retval & 0x80)) {
			cs8409_apple_check_status(codec, 10, 10);
			apple->headset_phase = 1;
		} else {
			codec_dbg(codec, "boot headphone removed during probe\n");
		}

		cs8409_apple_external_device_unsolicited_response(codec, 1, 0);
		retval = cs42l83_headphone_sense(codec);
		retval = cs42l83_headphone_sense(codec);
		retval = cs42l83_headphone_sense(codec);
		if (retval >= 0 && (retval & 0x80))
			cs8409_apple_plugin_handle_detect(codec);
		retval = cs42l83_headphone_sense(codec);
		if (retval >= 0 && (retval & 0x80)) {
			retval = cs8409_apple_read_gpio_status(codec);
			retval = cs8409_apple_read_gpio_status(codec);
			retval = cs8409_apple_read_gpio_status(codec);
			retval = cs8409_apple_read_gpio_status(codec);
		}

		cs8409_apple_plugin_complete_detect(codec, 1);
		retval = cs8409_apple_wait_for_interrupt(codec, 1, 50);
		if (retval)
			cs8409_apple_external_device_unsolicited_response(codec, 1, 1);
		else
			codec_warn(codec, "boot headset detect irq timeout\n");
		if (apple->have_mic) {
			retval = cs8409_apple_wait_for_interrupt(codec, 4, 50);
			if (retval)
				cs8409_apple_external_device_unsolicited_response(codec, 1, 1);
			else
				codec_warn(codec, "boot button detect irq timeout\n");
		}

		retval = cs42l83_headphone_sense(codec);
		if (retval >= 0 && (retval & 0x80)) {
			if (apple->have_mic) {
				cs8409_apple_intmic_linein_disable(codec);
				cs42l83_headset_mic_format_setup_enable(codec, 0, 1);
				cs42l83_run_ops(codec,
						cs42l83_mic_input_enable_ops,
						ARRAY_SIZE(cs42l83_mic_input_enable_ops));
				snd_hda_codec_write(codec, CS8409_CS42L83_HP_MIC_PIN_NID, 0,
						    AC_VERB_SET_PIN_WIDGET_CONTROL,
						    0x00000020);
				snd_hda_codec_write(codec, CS8409_CS42L83_HP_MIC_PIN_NID, 0,
						    AC_VERB_SET_PIN_WIDGET_CONTROL,
						    0x00000020);
				cs8409_apple_set_headset_input_src(codec, true);
				cs42l83_run_ops(codec,
						cs42l83_btn_irq_enable_ops,
						ARRAY_SIZE(cs42l83_btn_irq_enable_ops));
				retval = cs8409_apple_wait_for_interrupt(codec, 1, 20);
				if (retval)
					cs8409_apple_external_device_unsolicited_response(codec,
											  1, 1);
				else
					codec_dbg(codec, "boot button detect: no pending irq\n");
			}
		} else {
			codec_dbg(codec, "boot headphone removed during init\n");
		}

		if (!apple->playing)
			cs8409_apple_mute_hp(codec);
	} else {
		cs8409_apple_setup_tdm_amps12(codec, 1, 1);
		cs8409_apple_setup_amp_pair(codec, 0, 0);
		cs8409_apple_setup_tdm_amps34(codec, 1);
		cs8409_apple_setup_amp_pair(codec, 1, 0);
		cs8409_apple_sync_converters(codec, true, true);
		cs8409_apple_sync_converters(codec, false, true);
		cs8409_apple_disable_amp_pair(codec, 0);
		cs8409_apple_disable_tdm_amps12(codec);
		cs8409_apple_disable_amp_pair(codec, 1);
		cs8409_apple_disable_tdm_amps34(codec);
		cs8409_apple_dmic_amp_default(codec, model->intmic_adc_nid, false);
		cs8409_apple_dmic_amp_default(codec, model->linein_amp_nid, false);
		cs8409_apple_dmic_amp_default(codec, model->intmic_adc_nid, false);
		cs8409_apple_dmic_amp_default(codec, model->linein_amp_nid, false);
		cs8409_apple_inputs_set_power(codec, AC_PWRST_D3);
		retval = cs8409_apple_read_gpio_status(codec);
		retval = cs8409_apple_read_gpio_status(codec);
		retval = cs8409_apple_read_gpio_status(codec);
		retval = cs42l83_headphone_sense(codec);
		cs8409_apple_dmic_amp_default(codec, model->intmic_adc_nid, false);
		cs8409_apple_dmic_amp_default(codec, model->linein_amp_nid, false);
		cs8409_apple_dmic_amp_default(codec, model->intmic_adc_nid, false);
		cs8409_apple_dmic_amp_default(codec, model->linein_amp_nid, false);
		retval = cs42l83_headphone_sense(codec);
		retval = cs42l83_headphone_sense(codec);
		cs8409_apple_really_update_stream_format(codec, model->intmic_adc_nid, 1, 0, 0);
		cs8409_apple_linein_volume_setup(codec, 0x27);
		cs8409_apple_dmic_format_disable(codec, model->linein_amp_nid, model->linein_nid,
						 model->reg82_linein_dmic_scl);
		cs8409_apple_dmic_stream_conn_off(codec, model->intmic_adc_nid,
						  true, 0x0000, 0x0000);
		cs8409_apple_dmic_stream_conn_off(codec, model->linein_amp_nid,
						  false, 0x0000, 0x0000);
		cs8409_apple_dmic_stream_off(codec, model->intmic_adc_nid);
		cs8409_apple_dmic_stream_off(codec, model->linein_amp_nid);
		cs8409_apple_volume_set(codec, model->intmic_adc_nid, 0x33);
		cs8409_apple_volume_set(codec, model->linein_amp_nid, 0x33);
	}

	return 0;
}

static void cs8409_apple_amps_enable_streaming(struct hda_codec *codec)
{
	cs8409_apple_setup_tdm_amps12(codec, 1, 0);
	cs8409_apple_setup_amp_pair(codec, 0, 1);
	cs8409_apple_setup_tdm_amps34(codec, 0);
	cs8409_apple_setup_amp_pair(codec, 1, 1);
	cs8409_apple_sync_converters(codec, true, false);
}

static void cs8409_apple_play_real(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || !apple->model)
		return;
	cs8409_apple_set_node_power(codec, codec->core.afg, AC_PWRST_D0);
	cs8409_apple_amps_enable_streaming(codec);
}

static void cs8409_apple_amps_disable_streaming(struct hda_codec *codec)
{
	cs8409_apple_sync_converters(codec, false, false);
	cs8409_apple_disable_amp_pair(codec, 0);
	cs8409_apple_disable_tdm_amps12(codec);
	cs8409_apple_disable_amp_pair(codec, 1);
	cs8409_apple_disable_tdm_amps34(codec);
	cs8409_apple_disable_amp_pair(codec, 0);
	cs8409_apple_disable_amp_pair(codec, 1);
}

static void cs8409_apple_playstop_real(struct hda_codec *codec)
{
	struct cs8409_spec *spec = codec->spec;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || !apple->model)
		return;
	cs8409_apple_amps_disable_streaming(codec);
	if (!apple->capturing) {
		if (spec) {
			cancel_delayed_work_sync(&spec->i2c_clk_work);
			cs8409_disable_i2c_clock(codec);
		}
		cs8409_apple_set_node_power(codec, codec->core.afg, AC_PWRST_D3);
		cs8409_apple_inputs_set_power(codec, AC_PWRST_D3);
	}
}

static void cs8409_apple_capture_real(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model;

	if (!apple || !apple->model)
		return;
	model = apple->model;
	cs8409_apple_set_node_power(codec, codec->core.afg, AC_PWRST_D0);
	cs8409_apple_inputs_set_power(codec, AC_PWRST_D0);
	cs8409_apple_intmic_format_setup_enable(codec, false);
	cs8409_apple_intmic_volume_setup(codec, 0x27);
	cs8409_apple_dmic_stream_on(codec, model->intmic_nid, model->reg82_intmic_dmic_scl);
	cs8409_apple_volume_unmute(codec, model->intmic_adc_nid);
	cs8409_apple_volume_unmute(codec, model->linein_amp_nid);
}

static void cs8409_apple_dmic_stream_reset(struct hda_codec *codec, hda_nid_t adc_nid,
					   unsigned int stream_id)
{
	cs8409_apple_set_node_power(codec, adc_nid, AC_PWRST_D0);
	snd_hda_codec_write(codec, adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, stream_id);
}

static void cs8409_apple_capturestop_real(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model;

	if (!apple || !apple->model)
		return;
	model = apple->model;
	cs8409_apple_dmic_stream_conn_off(codec, model->intmic_adc_nid, true, 0x0000, 0x0000);
	cs8409_apple_dmic_stream_conn_off(codec, model->linein_amp_nid, false, 0x0000, 0x0000);
	cs8409_apple_dmic_stream_reset(codec, model->intmic_adc_nid, 0x00000010);
	cs8409_apple_dmic_stream_reset(codec, model->linein_amp_nid, 0x00000000);
	cs8409_apple_volume_set(codec, model->intmic_adc_nid, 0x27);
	cs8409_apple_volume_mute(codec, model->intmic_adc_nid);
	cs8409_apple_volume_set(codec, model->intmic_nid, 0x00);
	cs8409_apple_dmic_format_disable(codec, model->intmic_adc_nid, model->intmic_nid,
					 model->reg82_intmic_dmic_scl);
	cs8409_apple_volume_set(codec, model->linein_amp_nid, 0x27);
	cs8409_apple_volume_mute(codec, model->linein_amp_nid);
	cs8409_apple_volume_set(codec, model->linein_nid, 0x00);
	cs8409_apple_dmic_format_disable(codec, model->linein_amp_nid, model->linein_nid,
					 model->reg82_linein_dmic_scl);
	cs8409_apple_inputs_set_power(codec, AC_PWRST_D3);
}

static int cs8409_apple_read_status_and_clear_interrupt(struct hda_codec *codec);
static int cs42l83_disambiguate_ur_from_int(struct hda_codec *codec);
static void cs8409_apple_interrupt_action(struct hda_codec *codec, int int_response);
static void
cs8409_apple_external_device_unsolicited_response(struct hda_codec *codec,
						  int skipcheck,
						  int perform)
{
	int retval;
	int retval_int;
	int ret_disambig;
	int int_response;

	if (!skipcheck) {
		retval = cs8409_apple_read_gpio_status(codec);
		if ((retval & 0x01) == 0x01)
			return;
	}

	retval_int = cs8409_apple_read_status_and_clear_interrupt(codec);
	ret_disambig = cs42l83_disambiguate_ur_from_int(codec);
	int_response = ((~ret_disambig) & retval_int);
	codec_dbg(codec, "irq status 0x%06x mask 0x%06x active 0x%06x\n",
		  retval_int, ret_disambig, int_response);
	if (int_response != 0 && perform)
		cs8409_apple_interrupt_action(codec, int_response);
}

static void cs8409_apple_check_status(struct hda_codec *codec, int msleeptim, int trycount)
{
	int loopcnt = 0;

	while (loopcnt < trycount) {
		cs8409_apple_read_gpio_status(codec);
		msleep(msleeptim);
		loopcnt++;
	}
}

static int cs8409_apple_wait_for_interrupt(struct hda_codec *codec, int msleeptim, int trycount)
{
	int retval = 0;
	int loopcnt = 0;

	while (loopcnt < trycount) {
		retval = cs8409_apple_read_gpio_status(codec);
		if ((retval & 0x01) != 0x01) {
			codec_dbg(codec, "irq asserted after %d polls\n",
				  loopcnt);
			return 1;
		}

		msleep(msleeptim);
		loopcnt++;
	}

	return 0;
}

static int cs42l83_read_status_and_clear_interrupt(struct hda_codec *codec);
static int cs8409_apple_read_status_and_clear_interrupt(struct hda_codec *codec)
{
	int retval = 0;
	int retint = 0;
	int status = 0;
	int loopmax = 11;
	int loopcnt = 0;

	retval = cs8409_apple_read_gpio_status(codec);
	if ((retval & 0x01) == 0x01)
		return 0;
	while (1) {
		status = cs42l83_read_status_and_clear_interrupt(codec);
		retint |= status;
		codec_dbg(codec, "irq read status 0x%08x accum 0x%08x\n",
			  status, retint);
		retval = cs8409_apple_read_gpio_status(codec);
		if (loopcnt >= loopmax) {
			codec_warn(codec, "irq clear max count exceeded\n");
			break;
		}

		loopcnt++;
		if ((retval & 0x01) == 0x01)
			break;
		msleep(10);
	}

	return retint;
}

static int cs42l83_read_status_and_clear_interrupt(struct hda_codec *codec)
{
	int retval;
	int retval_det1;
	int retval_det2;
	int retval_cdc;

	cs8409_apple_set_node_power(codec, codec->core.afg, AC_PWRST_D0);
	retval_det1 = cs42l83_i2c_read(codec, CS42L83_DET_INT1_STATUS);
	retval_det2 = cs42l83_i2c_read(codec, CS42L83_DET_INT2_STATUS);
	retval_cdc = cs42l83_i2c_read(codec, CS42L42_CODEC_STATUS);
	cs42l83_clear_irq_status_regs(codec, false);
	if (retval_det1 < 0)
		retval_det1 = 0;
	if (retval_det2 < 0)
		retval_det2 = 0;
	if (retval_cdc < 0)
		retval_cdc = 0;
	retval = ((retval_det1 & 0xff) << 16) | ((retval_det2 & 0xff) << 8) | (retval_cdc & 0xff);

	return retval;
}

static int cs42l83_disambiguate_ur_from_int(struct hda_codec *codec)
{
	int retval_det1;
	int retval_det2;
	int retval_cdc;
	int retval;

	cs8409_apple_set_node_power(codec, codec->core.afg, AC_PWRST_D0);
	retval_det1 = cs42l83_i2c_read(codec, CS42L42_DET_INT1_MASK);
	retval_det2 = cs42l83_i2c_read(codec, CS42L42_DET_INT2_MASK);
	retval_cdc = cs42l83_i2c_read(codec, CS42L42_CODEC_INT_MASK);
	if (retval_det1 < 0)
		retval_det1 = 0xff;
	if (retval_det2 < 0)
		retval_det2 = 0xff;
	if (retval_cdc < 0)
		retval_cdc = 0xff;
	retval = ((retval_det1 & 0xff) << 16) | ((retval_det2 & 0xff) << 8) | (retval_cdc & 0xff);
	return retval;
}

void cs42l83_set_power_state_on(struct hda_codec *codec, int instate)
{
	u8 pre_mask = instate ? 0x81 : 0x61;
	u8 wait_bit = instate ? 0x01 : 0x04;
	u8 post_mask = instate ? 0x04 : 0x08;
	int err, retval;
	int loopcnt;

	err = cs42l83_i2c_update_bits(codec, CS42L42_PWR_CTL1, pre_mask, 0x0);
	if (err < 0)
		return;
	for (loopcnt = 0; loopcnt < 0x14; loopcnt++) {
		retval = cs42l83_i2c_read(codec, CS42L42_SRCPL_INT_STATUS);
		if (retval == -EPERM || retval == -ENODEV)
			return;
		if (retval >= 0 && (retval & wait_bit) == wait_bit)
			break;
		msleep(2);
	}
	if (loopcnt == 0x14)
		codec_warn(codec, "srcpl lock timeout (instate=%d)\n",
			   instate);
	cs42l83_i2c_update_bits(codec, CS42L42_PWR_CTL1, post_mask, 0x0);
}

static void cs42l83_headset_amp_setup_tdm_sample_rate(struct hda_codec *codec)
{
	cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0380 | 0x0200, 0x0200);
	cs8409_vendor_coef_update(codec, CS8409_ASP2_CLK_CTRL3, 0x0007 | 0x0042, 0x0042);
	cs8409_vendor_coef_update(codec, CS8409_ASP2_CLK_CTRL2, 0x01ff | 0x10ff, 0x10ff);
}

static void cs42l83_headset_amp_setup_tdm_proper(struct hda_codec *codec, int full)
{
	int ret_coef0 = 0;

	if (full)
		cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0, 0);
	cs8409_vendor_coef_set_locked(codec, ASP2_Tx_RATE1, 0xaaaa);
	cs8409_vendor_coef_set_locked(codec, ASP2_Tx_NULL_INS_RMV, 0x0100);
	cs8409_vendor_coef_get_locked(codec, ASP2_A_TX_CTRL1);
	cs8409_vendor_coef_set_locked(codec, ASP2_A_TX_CTRL1, 0x0800);
	cs8409_vendor_coef_get_locked(codec, ASP2_A_TX_CTRL2);
	cs8409_vendor_coef_set_locked(codec, ASP2_A_TX_CTRL2, 0x0820);
	if (full) {
		ret_coef0 = cs8409_vendor_coef_get_locked(codec, CS8409_DEV_CFG1);
		cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG1, 0xb000);
		cs8409_vendor_coef_get_locked(codec, CS8409_ASP2_CLK_CTRL2);
		cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_CLK_CTRL2, 0x10ff);
		cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG1, 0xb000);
		if (ret_coef0 >= 0)
			cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG1, ret_coef0 | 0x2000);
		cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_CLK_CTRL1, 0x8000);
		cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_CLK_CTRL3, 0x0040);
		cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0xa800, 0xa800);
		cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG3, 0x0280);
		cs42l83_headset_amp_setup_tdm_sample_rate(codec);
		cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0040, 0x0040);
	}

	cs8409_apple_tdm_in_use(codec);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_INTRN_STS, 0x001f);
	cs8409_vendor_coef_update(codec, CS8409_ASP_UNS_RESP_MASK, 0x800f, 0x800f);
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0,
			    CS8409_APPLE_VENDOR_VERB_7F0,
			    CS8409_APPLE_7F0_ASP_ON);
}

static void cs42l83_headset_amp_format_setup(struct hda_codec *codec, int set_stream_id, int full)
{
	codec_dbg(codec, "headset amp setup: stream_id %d full %d\n",
		  set_stream_id, full);
	if (set_stream_id)
		cs8409_apple_really_update_stream_format(codec,
							 CS8409_PIN_ASP2_OUT_A,
							 1, 2, 0);
	else
		snd_hda_codec_write(codec, CS8409_PIN_ASP2_OUT_A, 0,
				    AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
	cs42l83_headset_amp_setup_tdm_proper(codec, full);
	snd_hda_codec_write(codec, CS8409_CS42L83_HP_PIN_NID, 0,
			    AC_VERB_SET_PIN_WIDGET_CONTROL, 0x000000c0);
}

static void cs8409_apple_headset_amp_disable_tdm_proper(struct hda_codec *codec, int full)
{
	cs8409_vendor_coef_get_locked(codec, ASP2_A_TX_CTRL1);
	cs8409_vendor_coef_set_locked(codec, ASP2_A_TX_CTRL1, 0x8800);
	cs8409_vendor_coef_get_locked(codec, ASP2_A_TX_CTRL2);
	cs8409_vendor_coef_set_locked(codec, ASP2_A_TX_CTRL2, 0x8820);
	if (full) {
		cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0xa800, 0x0000);
		cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0040, 0);
	}

	cs8409_apple_tdm_in_use(codec);
	if (full) {
		cs8409_vendor_coef_set_locked(codec, CS8409_ASP_UNS_RESP_MASK, 0x0000);
		snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0,
				    CS8409_APPLE_VENDOR_VERB_7F0,
				    CS8409_APPLE_7F0_OFF);
	} else {
		cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_INTRN_STS, 0x001f);
		cs8409_vendor_coef_get_locked(codec, CS8409_ASP_UNS_RESP_MASK);
		cs8409_vendor_coef_set_locked(codec, CS8409_ASP_UNS_RESP_MASK, 0x800f);
		snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0,
				    CS8409_APPLE_VENDOR_VERB_7F0,
				    CS8409_APPLE_7F0_ASP_ON);
	}
}

static void cs8409_apple_headset_amp_format_setup_disable(struct hda_codec *codec, int full)
{
	codec_dbg(codec, "headset amp disable: full %d\n", full);
	cs8409_apple_headset_amp_disable_tdm_proper(codec, full);
	snd_hda_codec_write(codec, CS8409_PIN_ASP2_OUT_A, 0,
			    AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
	snd_hda_codec_write(codec, CS8409_PIN_ASP2_OUT_A, 0,
			    AC_VERB_SET_STREAM_FORMAT, 0x00000000);
	snd_hda_codec_write(codec, CS8409_CS42L83_HP_PIN_NID, 0,
			    AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
}

static void cs42l83_headset_mic_format_setup_enable(struct hda_codec *codec,
						    int nullformat, int full)
{
	if (nullformat) {
		snd_hda_codec_write(codec, CS8409_PIN_ASP2_IN_A, 0,
				    AC_VERB_SET_STREAM_FORMAT,
				    CS8409_APPLE_FMT_44K1_24B_2CH);
		if (full)
			snd_hda_codec_write(codec, CS8409_PIN_ASP2_IN_A, 0,
					    AC_VERB_SET_CHANNEL_STREAMID,
					    0x00000010);
	} else {
		if (full)
			cs8409_apple_really_update_stream_format(codec,
								 CS8409_PIN_ASP2_IN_A,
								 1, 2, 0);
		else
			cs8409_apple_really_update_stream_format(codec,
								 CS8409_PIN_ASP2_IN_A,
								 1, 0, 0);
	}

	cs8409_vendor_coef_set_locked(codec, ASP2_Rx_RATE1, 0xaccc);
	cs8409_vendor_coef_set_locked(codec, ASP2_Rx_NULL_INS_RMV, 0x0001);
	cs8409_vendor_coef_get_locked(codec, ASP2_A_RX_CTRL1);
	cs8409_vendor_coef_set_locked(codec, ASP2_A_RX_CTRL1, 0x0800);
	cs8409_vendor_coef_get_locked(codec, ASP2_A_RX_CTRL2);
	cs8409_vendor_coef_set_locked(codec, ASP2_A_RX_CTRL2, 0x0820);
	cs8409_apple_tdm_in_use(codec);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_INTRN_STS, 0x001f);
	cs8409_vendor_coef_get_locked(codec, CS8409_ASP_UNS_RESP_MASK);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP_UNS_RESP_MASK, 0x800f);
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0,
			    CS8409_APPLE_VENDOR_VERB_7F0,
			    CS8409_APPLE_7F0_ASP_ON);
	if (full)
		snd_hda_codec_write(codec, CS8409_CS42L83_HP_MIC_PIN_NID, 0,
				    AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000020);
}

static void cs42l83_headset_mic_format_setup_disable(struct hda_codec *codec,
						     bool disable_asp2_clk)
{
	cs8409_vendor_coef_get_locked(codec, ASP2_A_RX_CTRL1);
	cs8409_vendor_coef_set_locked(codec, ASP2_A_RX_CTRL1, 0x8800);
	cs8409_vendor_coef_get_locked(codec, ASP2_A_RX_CTRL2);
	cs8409_vendor_coef_set_locked(codec, ASP2_A_RX_CTRL2, 0x8820);
	if (disable_asp2_clk) {
		cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0xa800, 0x0000);
		cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0040, 0);
	}

	cs8409_apple_tdm_in_use(codec);
	cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_INTRN_STS, 0x001f);
	cs8409_vendor_coef_update(codec, CS8409_ASP_UNS_RESP_MASK, 0, 0);
	snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0,
			    CS8409_APPLE_VENDOR_VERB_7F0,
			    CS8409_APPLE_7F0_ASP_ON);
	snd_hda_codec_write(codec, CS8409_PIN_ASP2_IN_A, 0,
			    AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
	snd_hda_codec_write(codec, CS8409_PIN_ASP2_IN_A, 0,
			    AC_VERB_SET_STREAM_FORMAT, 0x00000000);
	snd_hda_codec_write(codec, CS8409_CS42L83_HP_MIC_PIN_NID, 0,
			    AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
}

static void cs8409_apple_linein_format_setup_enable(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model = apple ? apple->model : NULL;

	if (!model)
		return;
	cs8409_apple_set_node_power(codec, model->linein_amp_nid, AC_PWRST_D0);
	cs8409_apple_really_update_stream_format(codec, model->linein_amp_nid, 1, 1, 0);
	cs8409_apple_set_node_power(codec, model->linein_amp_nid, AC_PWRST_D3);
	snd_hda_codec_write(codec, model->linein_amp_nid, 0, AC_VERB_SET_CONNECT_SEL, 0x00000000);
}

static void cs8409_apple_intmic_linein_resetup(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model = apple ? apple->model : NULL;

	if (!model)
		return;
	cs8409_apple_intmic_format_setup_enable(codec, true);
	cs8409_apple_intmic_volume_setup(codec, 0x27);
	cs8409_apple_dmic_stream_on(codec, model->intmic_nid, model->reg82_intmic_dmic_scl);
	cs8409_apple_linein_format_setup_enable(codec);
	cs8409_apple_linein_volume_setup(codec, 0x27);
	cs8409_apple_dmic_stream_on(codec, model->linein_nid, model->reg82_linein_dmic_scl);
	cs8409_apple_dmic_stream_conn_off(codec, model->intmic_adc_nid, true, 0x0100, 0x0100);
	cs8409_apple_dmic_stream_conn_off(codec, model->linein_amp_nid, false, 0x0000, 0x0000);
	cs8409_apple_dmic_stream_off(codec, model->intmic_adc_nid);
	cs8409_apple_dmic_stream_off(codec, model->linein_amp_nid);
	cs8409_apple_really_update_stream_format(codec, model->intmic_adc_nid, 1, 0, 0);
	cs8409_apple_linein_volume_setup(codec, 0x27);
	cs8409_apple_dmic_format_disable(codec, model->linein_amp_nid, model->linein_nid,
					 model->reg82_linein_dmic_scl);
	cs8409_apple_dmic_stream_conn_off(codec, model->intmic_adc_nid, true, 0x0100, 0x0000);
	cs8409_apple_dmic_stream_conn_off(codec, model->linein_amp_nid, false, 0x0000, 0x0000);
	cs8409_apple_dmic_stream_off(codec, model->intmic_adc_nid);
	cs8409_apple_dmic_stream_off(codec, model->linein_amp_nid);
	cs8409_apple_volume_mute(codec, model->intmic_adc_nid);
	cs8409_apple_volume_mute(codec, model->linein_amp_nid);
	cs8409_apple_volume_unmute(codec, model->intmic_adc_nid);
	cs8409_apple_volume_unmute(codec, model->linein_amp_nid);
	cs8409_apple_inputs_set_power(codec, AC_PWRST_D3);
}

static void cs8409_apple_unplug_handle_disconnect(struct hda_codec *codec);
static void cs8409_apple_headset_plugin_event(struct hda_codec *codec);
static void cs8409_apple_headset_unplug_event(struct hda_codec *codec);
static void cs8409_apple_headset_type_detect_event(struct hda_codec *codec);
static void cs8409_apple_enable_headset_streaming(struct hda_codec *codec, bool enable_output);
static void cs8409_apple_headset_button_detect_event(struct hda_codec *codec);
static void cs8409_apple_headset_button_event(struct hda_codec *codec, int buttons);
static void cs8409_apple_plugin_event_continued(struct hda_codec *codec);
static void cs8409_apple_interrupt_action(struct hda_codec *codec, int int_response)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return;

	/*
	 * Draining multiple CS42L83 status reads can coalesce a stale
	 * tip-unplug bit with button-detect completion. If physical jack
	 * sense confirms the plug is still inserted (register 0x77 echoed
	 * in the upper byte and presence bit 0x80 set), clear the stale
	 * unplug bit so button detection completes normally.
	 */
	if ((int_response & CS8409_APPLE_IRQ_TIP_SENSE_UNPLUG) &&
	    (int_response & CS8409_APPLE_IRQ_BUTTON_DETECT_MAIN) &&
	    apple->jack_present == 1 && apple->have_mic) {
		int sense = cs42l83_headphone_sense(codec);

		if (sense >= 0 && (sense & 0x80)) {
			codec_dbg(codec,
				  "ignoring coalesced unplug (0x%08x), jack present (0x%04x)\n",
				  int_response, sense);
			int_response &= ~CS8409_APPLE_IRQ_TIP_SENSE_UNPLUG;
		}
	}

	if ((int_response & CS8409_APPLE_IRQ_TIP_SENSE_PLUG) ==
	    CS8409_APPLE_IRQ_TIP_SENSE_PLUG) {
		codec_dbg(codec, "jack: plug event\n");
		cs8409_apple_headset_plugin_event(codec);
	} else if ((int_response & CS8409_APPLE_IRQ_TIP_SENSE_UNPLUG) ==
		   CS8409_APPLE_IRQ_TIP_SENSE_UNPLUG) {
		codec_dbg(codec, "jack: unplug event\n");
		cs8409_apple_mark_jack(codec);
		cs8409_apple_headset_unplug_event(codec);
	} else if ((int_response & CS8409_APPLE_IRQ_HSDET_AUTO_DONE) ==
		   CS8409_APPLE_IRQ_HSDET_AUTO_DONE) {
		codec_dbg(codec, "jack: headset detected\n");
		cs8409_apple_headset_type_detect_event(codec);
		if (!(apple->have_mic)) {
			cs8409_apple_mark_jack(codec);
			cs8409_apple_plugin_event_continued(codec);
			cs8409_apple_jack_report_sync(codec);
		}
	} else if (int_response & CS8409_APPLE_IRQ_BUTTON_DETECT_MAIN) {
		codec_dbg(codec, "jack: buttons detected\n");
		cs8409_apple_headset_button_detect_event(codec);
		cs8409_apple_mark_jack(codec);
		cs8409_apple_plugin_event_continued(codec);
		cs8409_apple_jack_report_sync(codec);
	} else if (((int_response & CS8409_APPLE_IRQ_BUTTON_UP_PRESS) ==
		    CS8409_APPLE_IRQ_BUTTON_UP_PRESS) ||
		   ((int_response & CS8409_APPLE_IRQ_BUTTON_DOWN_PRESS) ==
		    CS8409_APPLE_IRQ_BUTTON_DOWN_PRESS) ||
		   ((int_response & CS8409_APPLE_IRQ_BUTTON_TOGGLE_UP_PRESS) ==
		    CS8409_APPLE_IRQ_BUTTON_TOGGLE_UP_PRESS) ||
		   ((int_response & CS8409_APPLE_IRQ_BUTTON_TOGGLE_DOWN_PRESS) ==
		    CS8409_APPLE_IRQ_BUTTON_TOGGLE_DOWN_PRESS)) {
		cs8409_apple_headset_button_event(codec, int_response);
	} else if ((int_response & CS8409_APPLE_IRQ_BUTTON_RELEASE) ==
		   CS8409_APPLE_IRQ_BUTTON_RELEASE) {
		cs8409_apple_headset_button_event(codec, int_response);
	} else if ((int_response & CS8409_APPLE_IRQ_PDN_DONE) ==
		   CS8409_APPLE_IRQ_PDN_DONE) {
		codec_dbg(codec, "jack: power down done\n");
	} else {
		codec_warn(codec, "unknown irq 0x%08x\n", int_response);
	}
}

static void cs8409_apple_plugin_event_continued(struct hda_codec *codec)
{
	struct cs8409_spec *spec = codec->spec;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	bool headset_plugged_in;
	int retval = 0;

	if (!spec || !apple || !apple->model)
		return;
	headset_plugged_in = cs42l83_is_headphone_plugged(codec);
	codec_dbg(codec, "plug finish: plugged %d phase %d\n",
		  headset_plugged_in, apple->headset_phase);
	if (headset_plugged_in) {
		if (apple->playing) {
			cs8409_apple_amps_disable_streaming(codec);
			cs8409_apple_enable_headset_streaming(codec, true);
			apple->headset_play_format_setup_needed = 0;
		}

		if (apple->headset_phase >= 2) {
			if (apple->capturing)
				cs8409_apple_set_node_power(codec,
							    apple->model->linein_amp_nid,
							    AC_PWRST_D3);
			else
				cs8409_apple_inputs_set_power(codec, AC_PWRST_D3);
			retval = cs42l83_headphone_sense(codec);
			if (retval < 0 || !(retval & 0x80))
				codec_dbg(codec,
					  "headphone disconnected during plug finish (0x%x)\n",
					  retval);
			if (apple->have_mic) {
				if (apple->capturing && !apple->capturing_headset) {
					codec_dbg(codec, "switching active capture to headset mic\n");
					snd_hda_codec_cleanup_stream(codec,
								     apple->model->intmic_adc_nid);
					cs8409_apple_capturestop_real(codec);
				}

				cs8409_apple_intmic_linein_disable(codec);
				cs8409_apple_set_headset_input_src(codec, true);
				cs42l83_run_ops(codec,
						cs42l83_btn_irq_enable_ops,
						ARRAY_SIZE(cs42l83_btn_irq_enable_ops));
				if (apple->capturing && !apple->capturing_headset &&
				    spec->gen.cur_adc_stream_tag) {
					cs8409_apple_store_stream_format(
						codec, CS8409_PIN_ASP2_IN_A,
						spec->gen.cur_adc_stream_tag,
						spec->gen.cur_adc_format);
					if (apple->headset_play_format_setup_needed) {
						cs8409_apple_headplay_real(codec,
									   apple->playing != 0);
						apple->headset_play_format_setup_needed = 0;
					}
					if (apple->headset_capture_format_setup_needed) {
						cs8409_apple_headcapture_real(codec);
						apple->headset_capture_format_setup_needed = 0;
					}
					snd_hda_codec_setup_stream(codec,
								   CS8409_PIN_ASP2_IN_A,
								   spec->gen.cur_adc_stream_tag,
								   0,
								   spec->gen.cur_adc_format);
					spec->gen.cur_adc = CS8409_PIN_ASP2_IN_A;
					apple->capturing_headset = 1;
				}
			}
		}
	}
}

static void cs8409_apple_headset_plugin_event(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	cs8409_apple_plugin_handle_detect(codec);
	cs8409_apple_read_gpio_status(codec);
	msleep(1800);
	cs8409_apple_plugin_complete_detect(codec, 1);
	if (apple->jack_present == 0) {
		codec_dbg(codec,
			  "headphone removed before detect completed, handling as unplug\n");
		cs8409_apple_mark_jack(codec);
		cs8409_apple_unplug_handle_disconnect(codec);
	}

	apple->headset_phase = 3;
}

static void cs8409_apple_plugin_handle_detect(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	WRITE_ONCE(apple->have_mic, 0);
	apple->have_buttons = 0;
	WRITE_ONCE(apple->jack_present, 2);
	cs8409_apple_set_node_power(codec, codec->core.afg, AC_PWRST_D0);
	cs42l83_run_ops(codec, cs42l83_plugin_handle_ops,
			ARRAY_SIZE(cs42l83_plugin_handle_ops));
}

static void cs8409_apple_plugin_complete_detect(struct hda_codec *codec, int unplug)
{
	int retval;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	retval = cs42l83_headphone_sense(codec);
	if (retval >= 0 && (retval & 0x80)) {
		WRITE_ONCE(apple->jack_present, 1);
		apple->headset_enable = 1;
		cs42l83_run_ops(codec, cs42l83_plug_detect_pre_ops,
				ARRAY_SIZE(cs42l83_plug_detect_pre_ops));
		if (unplug)
			cs42l83_det_int1_setup(codec, false);
		cs42l83_run_ops(codec, cs42l83_plug_detect_post_ops,
				ARRAY_SIZE(cs42l83_plug_detect_post_ops));
	} else {
		WRITE_ONCE(apple->jack_present, 0);
		apple->headset_enable = 0;
		codec_dbg(codec, "plug detect: no headphone present\n");
	}
}

static void cs8409_apple_headset_type_detect_event(struct hda_codec *codec)
{
	int headset_type = 0;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	cs42l83_run_ops(codec, cs42l83_hs_auto_int_off_ops,
			ARRAY_SIZE(cs42l83_hs_auto_int_off_ops));
	headset_type = cs42l83_i2c_read(codec, CS42L42_HS_DET_STATUS);
	if (headset_type < 0) {
		codec_err(codec, "headset type i2c read failed (%d)\n",
			  headset_type);
		return;
	}

	headset_type = headset_type & 0x3;
	if (headset_type == 0x00 || headset_type == 0x01)
		WRITE_ONCE(apple->have_mic, 1);
	codec_dbg(codec, "headset type %d, mic %d\n", headset_type,
		  READ_ONCE(apple->have_mic));
	cs42l83_run_ops(codec, cs42l83_hs_detect_finish_ops,
			ARRAY_SIZE(cs42l83_hs_detect_finish_ops));
	if (apple->have_mic)
		cs42l83_run_ops(codec, cs42l83_hs_mic_btn_detect_ops,
				ARRAY_SIZE(cs42l83_hs_mic_btn_detect_ops));
	else
		cs42l83_run_ops(codec, cs42l83_hs_nomic_ops,
				ARRAY_SIZE(cs42l83_hs_nomic_ops));
}

static void cs8409_apple_headset_button_detect_event(struct hda_codec *codec)
{
	int ret_button;
	int ret_mic;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	ret_button = cs42l83_handle_button_detect(codec);
	if (ret_button & CS8409_APPLE_IRQ_BUTTON_DETECT_MASK)
		apple->have_buttons = 1;
	codec_dbg(codec, "button detect 0x%08x, buttons %d\n",
		  ret_button, apple->have_buttons);
	ret_mic = cs42l83_mic_connected(codec);
	codec_dbg(codec, "mic detect 0x%08x\n", ret_mic);
	if ((ret_mic & CS8409_APPLE_IRQ_MIC_CONNECT) !=
	    CS8409_APPLE_IRQ_MIC_CONNECT)
		codec_dbg(codec, "headset mic not connected (0x%02x)\n",
			  ret_mic);
}

static void cs8409_apple_headset_button_event(struct hda_codec *codec, int buttons)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	int btn_state = 0;

	if (!apple || !apple->have_buttons)
		return;
	lockdep_assert_held(&apple->mutex);
	codec_dbg(codec, "button event 0x%08x\n", buttons);
	if (buttons & CS8409_APPLE_IRQ_BUTTON_TOGGLE_DOWN_PRESS)
		btn_state |= SND_JACK_BTN_0;
	if (buttons & CS8409_APPLE_IRQ_BUTTON_UP_PRESS)
		btn_state |= SND_JACK_BTN_1;
	if (buttons & CS8409_APPLE_IRQ_BUTTON_DOWN_PRESS)
		btn_state |= SND_JACK_BTN_2;
	if (btn_state) {
		apple->button_seq++;
		snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, btn_state);
		cs8409_apple_jack_report_sync(codec);
		if (buttons & (CS8409_APPLE_IRQ_BUTTON_RELEASE |
			       CS8409_APPLE_IRQ_BUTTON_TOGGLE_UP_PRESS))
			apple->button_release_pending = true;
	} else if (buttons & (CS8409_APPLE_IRQ_BUTTON_RELEASE |
			      CS8409_APPLE_IRQ_BUTTON_TOGGLE_UP_PRESS)) {
		snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, 0);
		cs8409_apple_jack_report_sync(codec);
	}
}

static void cs8409_apple_intmic_linein_disable(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model = apple ? apple->model : NULL;

	if (!model)
		return;
	cs8409_apple_dmic_stream_conn_off(codec, model->intmic_adc_nid, true, 0x0000, 0x0000);
	cs8409_apple_dmic_stream_conn_off(codec, model->linein_amp_nid, false, 0x0000, 0x0000);
	cs8409_apple_dmic_stream_off(codec, model->intmic_adc_nid);
	cs8409_apple_dmic_stream_off(codec, model->linein_amp_nid);
	cs8409_apple_intmic_volume_setup(codec, 0x27);
	cs8409_apple_dmic_format_disable(codec, model->intmic_adc_nid, model->intmic_nid,
					 model->reg82_intmic_dmic_scl);
	cs8409_apple_linein_volume_setup(codec, 0x27);
	cs8409_apple_dmic_format_disable(codec, model->linein_amp_nid, model->linein_nid,
					 model->reg82_linein_dmic_scl);
}

static void cs8409_apple_headset_unplug_event(struct hda_codec *codec)
{
	int retval;

	retval = cs42l83_headphone_sense(codec);
	if (retval >= 0 && (retval & 0x80))
		codec_dbg(codec, "unplug: headphone still sensed (0x%x)\n",
			  retval);
	else if (retval >= 0)
		cs8409_apple_unplug_handle_disconnect(codec);
}

static void cs8409_apple_unplug_handle_disconnect(struct hda_codec *codec)
{
	int retval;
	struct cs8409_spec *spec = codec->spec;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!spec || !apple || !apple->model)
		return;
	cs42l83_run_ops(codec, cs42l83_unplug_init_ops,
			ARRAY_SIZE(cs42l83_unplug_init_ops));
	if (apple->have_mic)
		cs42l83_run_ops(codec, cs42l83_unplug_mic_ops,
				ARRAY_SIZE(cs42l83_unplug_mic_ops));

	retval = cs42l83_headphone_sense(codec);
	if (retval >= 0 && (retval & 0x80)) {
		codec_warn(codec, "unplug: headphone still sensed, re-arming unplug irq\n");
		cs42l83_det_int1_setup(codec, false);
		return;
	} else if (retval >= 0) {
		WRITE_ONCE(apple->jack_present, 0);
		apple->have_buttons = 0;
		apple->button_release_pending = false;
		snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, 0);
		cs8409_apple_jack_report_sync(codec);
		if (apple->playing || apple->headset_play_format_setup_needed == 0) {
			cs42l83_headset_enable_off(codec);
			cs42l83_power_off_codec_output(codec);
			cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_EN, 0x0000);
			if (apple->have_mic && apple->headset_mic_configured) {
				cs8409_apple_headset_amp_format_setup_disable(codec, 0);
			} else {
				cs42l83_run_ops(codec, cs42l83_power_off_ops,
						ARRAY_SIZE(cs42l83_power_off_ops));
				cs8409_apple_headset_amp_format_setup_disable(codec, 1);
			}

			cs42l83_headset_enable_off(codec);
			cs42l83_power_off_codec_output(codec);
		}

		msleep(100);
		if (apple->playing)
			cs8409_apple_amps_enable_streaming(codec);
		if (!(apple->have_mic)) {
			if (apple->capturing)
				cs8409_apple_set_node_power(codec,
							    apple->model->linein_amp_nid,
							    AC_PWRST_D3);
			else
				cs8409_apple_inputs_set_power(codec, AC_PWRST_D3);
		}

		retval = cs42l83_headphone_sense(codec);
		if (retval >= 0 && (retval & 0x80))
			codec_warn(codec,
				   "unplug: headphone sensed again during teardown (0x%x)\n",
				   retval);
		else if (retval >= 0) {
			if (apple->have_mic && apple->headset_mic_configured) {
				if (apple->capturing && apple->capturing_headset)
					snd_hda_codec_cleanup_stream(codec,
								     CS8409_PIN_ASP2_IN_A);
				cs42l83_run_ops(codec, cs42l83_mic_disable_ops,
						ARRAY_SIZE(cs42l83_mic_disable_ops));
				cs42l83_run_ops(codec, cs42l83_power_off_ops,
						ARRAY_SIZE(cs42l83_power_off_ops));
				cs42l83_headset_mic_format_setup_disable(codec, true);
				cs8409_apple_set_headset_input_src(codec, false);
				cs8409_apple_intmic_linein_resetup(codec);
				if (apple->capturing && apple->capturing_headset &&
				    spec->gen.cur_adc_stream_tag) {
					codec_dbg(codec, "switching active capture back to internal mic\n");
					cs8409_apple_store_stream_format(
						codec,
						apple->model->intmic_adc_nid,
						spec->gen.cur_adc_stream_tag,
						spec->gen.cur_adc_format);
					cs8409_apple_capture_real(codec);
					snd_hda_codec_setup_stream(codec,
								   apple->model->intmic_adc_nid,
								   spec->gen.cur_adc_stream_tag, 0,
								   spec->gen.cur_adc_format);
					spec->gen.cur_adc = apple->model->intmic_adc_nid;
					apple->capturing_headset = 0;
				}
			}

			if (apple->capturing)
				cs8409_apple_set_node_power(codec,
							    apple->model->linein_amp_nid,
							    AC_PWRST_D3);
			else if (apple->playing || apple->have_mic)
				cs8409_apple_inputs_set_power(codec, AC_PWRST_D3);
			cs42l83_run_ops(codec, cs42l83_unplug_finish_ops,
					ARRAY_SIZE(cs42l83_unplug_finish_ops));
		}
	}

	WRITE_ONCE(apple->jack_present, 0);
	WRITE_ONCE(apple->have_mic, 0);
	apple->have_buttons = 0;
	apple->headset_play_format_setup_needed = 1;
	apple->headset_capture_format_setup_needed = 1;
}

bool cs8409_apple_jack_changed(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	int gpio, sense;

	if (!apple)
		return false;
	gpio = cs8409_apple_read_gpio_status(codec);
	if (gpio < 0)
		return false;
	if ((gpio & 0x01) == 0)
		return true;
	sense = cs42l83_headphone_sense(codec);
	if (sense >= 0 && (!!(sense & 0x80) != (apple->jack_present == 1)))
		return true;
	return false;
}

void cs8409_apple_reconcile_jack(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	int sense;

	if (!apple)
		return;
	lockdep_assert_held(&apple->mutex);

	/* Drain and dispatch any latched CS42L83 interrupt (active-low GPIO 0x01) */
	cs8409_apple_external_device_unsolicited_response(codec, 0, 1);

	/* Reconcile physical headphone sense in case jack state changed without a latched IRQ */
	sense = cs42l83_headphone_sense(codec);
	if (sense < 0)
		return;
	if (apple->jack_present == 1 && !(sense & 0x80)) {
		codec_dbg(codec, "reconcile: headphone removed while suspended\n");
		cs8409_apple_mark_jack(codec);
		cs8409_apple_unplug_handle_disconnect(codec);
	} else if (apple->jack_present == 0 && (sense & 0x80)) {
		codec_dbg(codec, "reconcile: headphone inserted while suspended\n");
		cs8409_apple_headset_plugin_event(codec);
	}

	if (apple->jack_present == 1 && apple->playing &&
	    apple->headset_play_format_setup_needed == 0)
		cs8409_apple_unmute_hp(codec);
}

static void cs42l83_headset_play_setup_on(struct hda_codec *codec)
{
	cs42l83_run_ops(codec, cs42l83_play_setup_pre_ops,
			ARRAY_SIZE(cs42l83_play_setup_pre_ops));
	cs42l83_setup_audio_output(codec);
	cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_EN, 0x000c);
}

static void cs42l83_headset_disable(struct hda_codec *codec)
{
	cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_EN, 0x0000);
	cs42l83_run_ops(codec, cs42l83_power_off_ops,
			ARRAY_SIZE(cs42l83_power_off_ops));
}

static void cs8409_apple_enable_headset_streaming(struct hda_codec *codec, bool enable_output)
{
	cs8409_apple_read_gpio_status(codec);
	cs42l83_headset_amp_format_setup(codec, 1, 1);
	cs42l83_headset_play_setup_on(codec);
	if (enable_output) {
		cs42l83_set_power_state_on(codec, 0);
		cs42l83_headset_enable_on(codec);
	}
}

static void cs8409_apple_disable_headset_streaming(struct hda_codec *codec)
{
	cs42l83_headset_enable_off(codec);
	cs42l83_power_off_codec_output(codec);
	cs42l83_headset_disable(codec);
	cs8409_apple_headset_amp_format_setup_disable(codec, 1);
	cs42l83_headset_enable_off(codec);
	cs42l83_power_off_codec_output(codec);
}

static void cs8409_apple_headplay_real(struct hda_codec *codec, bool enable_output)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || !apple->model)
		return;
	if (apple->headset_enable == 1)
		cs8409_apple_enable_headset_streaming(codec, enable_output);
}

static void cs8409_apple_headplaystop_real(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || !apple->model)
		return;
	cs8409_apple_disable_headset_streaming(codec);
}

static void cs8409_apple_enable_headset_mic_streaming(struct hda_codec *codec)
{
	cs8409_apple_read_gpio_status(codec);
	cs42l83_headset_mic_format_setup_enable(codec, 0, 1);
	cs42l83_run_ops(codec, cs42l83_mic_input_enable_ops,
			ARRAY_SIZE(cs42l83_mic_input_enable_ops));
	cs42l83_set_power_state_on(codec, 1);
	cs42l83_headset_mic_adc_unmutevol(codec, 1);
}

static void cs8409_apple_disable_headset_mic_streaming(struct hda_codec *codec)
{
	cs42l83_headset_mic_adc_unmutevol(codec, 0);
	cs42l83_run_ops(codec, cs42l83_power_off_input_ops,
			ARRAY_SIZE(cs42l83_power_off_input_ops));
	cs42l83_run_ops(codec, cs42l83_mic_disable_ops,
			ARRAY_SIZE(cs42l83_mic_disable_ops));
	cs42l83_headset_mic_format_setup_disable(codec, false);
	cs42l83_headset_mic_adc_unmutevol(codec, 0);
	cs42l83_run_ops(codec, cs42l83_power_off_input_ops,
			ARRAY_SIZE(cs42l83_power_off_input_ops));
}

static void cs8409_apple_headcapture_real(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || !apple->model)
		return;
	if (apple->headset_enable == 1)
		cs8409_apple_enable_headset_mic_streaming(codec);
}

static void cs8409_apple_headcapturestop_real(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || !apple->model)
		return;
	cs8409_apple_disable_headset_mic_streaming(codec);
}

int cs8409_apple_boot_setup(struct hda_codec *codec)
{
	struct cs8409_spec *spec = codec->spec;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!spec || !apple || !apple->model) {
		codec_warn(codec, "unknown subsystem id 0x%08x\n",
			   codec->core.subsystem_id);
		return -ENODEV;
	}
	lockdep_assert_held(&apple->mutex);
	cancel_delayed_work_sync(&spec->i2c_clk_work);
	mutex_lock(&spec->i2c_mux);
	spec->i2c_clck_enabled = 0;
	mutex_unlock(&spec->i2c_mux);

	return cs8409_apple_real_config(codec);
}

void cs8409_apple_unsol_response(struct hda_codec *codec, unsigned int res)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || apple->headset_phase == 0)
		return;
	lockdep_assert_held(&apple->mutex);
	cs8409_apple_external_device_unsolicited_response(codec, 0, 1);
}

void cs8409_apple_pcm_playback_pre_prepare_hook(struct hda_pcm_stream *hinfo,
						struct hda_codec *codec,
						unsigned int stream_tag,
						unsigned int format,
						struct snd_pcm_substream *substream,
						int action)
{
	struct cs8409_apple_state *apple;

	if (WARN_ON_ONCE(!codec))
		return;
	apple = cs8409_apple_state(codec);
	if (!apple)
		return;
	lockdep_assert_held(&apple->mutex);
	if (action == HDA_GEN_PCM_ACT_PREPARE) {
		apple->play_init_count++;
		cs8409_apple_store_stream_format(codec, CS8409_PIN_ASP1_OUT_A,
						 stream_tag, format);
		cs8409_apple_store_stream_format(codec, CS8409_PIN_ASP1_OUT_B,
						 stream_tag, format);
		cs8409_apple_store_stream_format(codec, CS8409_PIN_ASP2_OUT_A,
						 stream_tag, format);
		apple->stream_channels = (substream && substream->runtime) ?
					 substream->runtime->channels : 2;
		if (apple->play_init_count == 1) {
			if (apple->jack_present) {
				if (apple->have_mic) {
					if (apple->headset_play_format_setup_needed) {
						cs8409_apple_headplay_real(codec, true);
						apple->headset_play_format_setup_needed = 0;
					} else {
						cs8409_apple_really_update_stream_format(
							codec,
							CS8409_PIN_ASP2_OUT_A,
							1, 2, 0);
						cs8409_apple_unmute_hp(codec);
					}
				} else {
					cs8409_apple_headplay_real(codec, true);
					apple->headset_play_format_setup_needed = 0;
				}
			} else {
				cs8409_apple_play_real(codec);
			}
			apple->playing = 0;
		} else {
			/*
			 * Keep HDA converter stream tag/format/channel mapping synced
			 * across repeated prepare calls (e.g. XRUN recovery) without
			 * re-running heavy I2C amp initialization.
			 */
			if (apple->jack_present) {
				cs8409_apple_really_update_stream_format(codec,
									 CS8409_PIN_ASP2_OUT_A,
									 1, 2, 0);
			} else {
				cs8409_apple_really_update_stream_format(codec,
									 CS8409_PIN_ASP1_OUT_A,
									 1, 2, 0);
				cs8409_apple_really_update_stream_format(codec,
									 CS8409_PIN_ASP1_OUT_B,
									 1, 2,
									 (apple->stream_channels ==
									  2) ? 0 : 2);
			}
		}
	}
}

void cs8409_apple_playback_pcm_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec,
				    struct snd_pcm_substream *substream, int action)
{
	struct cs8409_apple_state *apple;

	if (WARN_ON_ONCE(!codec))
		return;
	apple = cs8409_apple_state(codec);
	if (!apple)
		return;
	if (action == HDA_GEN_PCM_ACT_OPEN || action == HDA_GEN_PCM_ACT_PREPARE ||
	    action == HDA_GEN_PCM_ACT_CLEANUP)
		lockdep_assert_held(&apple->mutex);
	if (action == HDA_GEN_PCM_ACT_OPEN) {
		apple->play_init_count = 0;
	} else if (action == HDA_GEN_PCM_ACT_PREPARE) {
		apple->playing = 1;
	} else if (action == HDA_GEN_PCM_ACT_CLEANUP) {
		apple->playing = 0;
		apple->play_init_count = 0;
		if (apple->jack_present) {
			if (!(apple->capturing && apple->capturing_headset)) {
				cs8409_apple_headplaystop_real(codec);
				apple->headset_play_format_setup_needed = 1;
			} else {
				cs8409_apple_mute_hp(codec);
			}
		} else {
			cs8409_apple_playstop_real(codec);
		}
	}
}

void cs8409_apple_pcm_capture_pre_prepare_hook(struct hda_pcm_stream *hinfo,
					       struct hda_codec *codec,
					       unsigned int stream_tag,
					       unsigned int format,
					       struct snd_pcm_substream *substream,
					       int action)
{
	struct cs8409_apple_state *apple;

	if (WARN_ON_ONCE(!codec))
		return;
	apple = cs8409_apple_state(codec);
	if (!apple)
		return;
	lockdep_assert_held(&apple->mutex);
	if (action == HDA_GEN_PCM_ACT_PREPARE) {
		hda_nid_t nid = cs8409_apple_get_active_capture_nid(codec, hinfo);

		apple->capture_init_count++;
		cs8409_apple_store_stream_format(codec, nid, stream_tag, format);
		if (apple->capture_init_count == 1) {
			if (apple->jack_present && apple->have_mic) {
				apple->capturing_headset = 1;
				if (apple->headset_play_format_setup_needed) {
					cs8409_apple_headplay_real(codec, apple->playing != 0);
					apple->headset_play_format_setup_needed = 0;
				}
				if (apple->headset_capture_format_setup_needed) {
					cs8409_apple_headcapture_real(codec);
					apple->headset_capture_format_setup_needed = 0;
				}
			} else {
				apple->capturing_headset = 0;
				cs8409_apple_capture_real(codec);
			}
			apple->capturing = 0;
		}
	}
}

void cs8409_apple_capture_pcm_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec,
				   struct snd_pcm_substream *substream, int action)
{
	struct cs8409_apple_state *apple;

	if (WARN_ON_ONCE(!codec))
		return;
	apple = cs8409_apple_state(codec);
	if (!apple)
		return;
	if (action == HDA_GEN_PCM_ACT_OPEN || action == HDA_GEN_PCM_ACT_PREPARE ||
	    action == HDA_GEN_PCM_ACT_CLEANUP)
		lockdep_assert_held(&apple->mutex);
	if (action == HDA_GEN_PCM_ACT_OPEN) {
		apple->capture_init_count = 0;
	} else if (action == HDA_GEN_PCM_ACT_PREPARE) {
		apple->capturing = 1;
	} else if (action == HDA_GEN_PCM_ACT_CLEANUP) {
		apple->capturing = 0;
		apple->capture_init_count = 0;
		if (apple->capturing_headset) {
			if (apple->headset_capture_format_setup_needed == 0) {
				cs8409_apple_headcapturestop_real(codec);
				apple->headset_capture_format_setup_needed = 1;
			}
			if (!apple->playing && apple->headset_play_format_setup_needed == 0) {
				cs8409_apple_headplaystop_real(codec);
				apple->headset_play_format_setup_needed = 1;
			}
			apple->capturing_headset = 0;
		} else {
			cs8409_apple_capturestop_real(codec);
		}
	}
}

static int cs8409_apple_real_config(struct hda_codec *codec)
{
	int err;

	err = cs8409_apple_boot_setup_real(codec);
	if (err < 0)
		return err;
	snd_hda_sync_power_state(codec, 0x48, AC_PWRST_D0);
	snd_hda_sync_power_state(codec, 0x49, AC_PWRST_D0);
	snd_hda_sync_power_state(codec, 0x4a, AC_PWRST_D0);
	snd_hda_sync_power_state(codec, 0x4b, AC_PWRST_D0);

	return 0;
}
