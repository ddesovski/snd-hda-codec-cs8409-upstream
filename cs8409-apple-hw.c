// SPDX-License-Identifier: GPL-2.0-or-later
/* Apple CS8409 TDM/amp hardware programming & headset state machine */

#include "cs8409-apple.h"

static struct hda_cvt_setup_apple *
get_hda_cvt_setup_apple_8409(struct hda_codec *codec, hda_nid_t nid)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (!apple)
                return NULL;

	switch (nid)
	{
		case 0x02:
			return &apple->nid_0x02;
		case 0x03:
			return &apple->nid_0x03;
		case 0x0a:
			return &apple->nid_0x0a;
		case 0x22:
			return &apple->nid_0x22;
		case 0x23:
			return &apple->nid_0x23;
		case 0x1a:
			return &apple->nid_0x1a;
		default:
			break;
	}

	codec_err(codec, "get_hda_cvt_setup_apple_8409: UNKNOWN NID!! 0x%02x\n", nid);

	return NULL;
}

static void cs_8409_really_update_stream_format(struct hda_codec *codec, hda_nid_t nid,
						int update_format_id, int update_stream_id,
						unsigned int new_channel_id)
{
	struct hda_cvt_setup_apple *papl;
	unsigned int ch;

	papl = get_hda_cvt_setup_apple_8409(codec, nid);
	if (!papl) {
		codec_err(codec, "cs_8409_really_update_stream_format: bad nid 0x%02x\n", nid);
		return;
	}

	ch = (update_stream_id == 2) ? new_channel_id : papl->channel_id;

	snd_hda_codec_setup_stream(codec, nid, papl->stream_tag, ch, papl->format_id);
	if (update_stream_id && papl->stream_tag)
		snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_CHANNEL_STREAMID,
				    (papl->stream_tag << 4) | ch);
	if (update_format_id && papl->format_id)
		snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_STREAM_FORMAT,
				    papl->format_id);
}

static void cs_8409_store_stream_format(struct hda_codec *codec, hda_nid_t nid, unsigned int stream_tag, unsigned int format)
{
        struct hda_cvt_setup_apple *papl = NULL;

        codec_dbg(codec, "cs_8409_store_stream_format nid 0x%02x\n",nid);

        papl = get_hda_cvt_setup_apple_8409(codec, nid);

        if (papl != NULL)
        {
                papl->stream_tag = stream_tag;
                papl->channel_id = 0;
                papl->format_id = format;

                codec_dbg(codec, "cs_8409_store_stream_format cached    tag 0x%08x chnl 0x%08x fmt 0x%08x\n", papl->stream_tag, papl->channel_id, papl->format_id);
	}
	else
                codec_err(codec, "cs_8409_store_stream_format bad nid 0x%02x FAIL!!\n", nid);

        codec_dbg(codec, "end cs_8409_store_stream_format\n");
}

static void switch_input_src(struct hda_codec *codec)
{
	struct hda_gen_spec *spec = codec->spec;
	struct hda_input_mux *imux = &spec->input_mux;
	struct nid_path *path;
	int i, c, nums;
	codec_dbg(codec, "switch_input_src enter\n");

	nums = spec->num_adc_nids;

	codec_dbg(codec, "switch_input_src num adc nids %d %d\n",nums,spec->dyn_adc_switch);

	for (c = 0; c < nums; c++) {
		codec_dbg(codec, "switch_input_src num_items %d\n",imux->num_items);
		for (i = 0; i < imux->num_items; i++) {
	                path = snd_hda_get_path_from_idx(codec, spec->input_paths[i][c]);
			if (path) {
				int in;
				codec_dbg(codec, "switch_input_src path active %d\n", path->active);
				for (in = path->depth - 1; in >= 0; in--) {
					codec_dbg(codec, "switch_input_src path nid %d: 0x%02x\n",
						  in, path->path[in]);
				}
				hda_nid_t dbg_nid = (path->depth > 1) ? path->path[1] :
						    ((path->depth > 0) ? path->path[0] : 0);

				if (path->active) {
					codec_dbg(codec, "switch_input_src path nid 0x%02x deactivate\n", dbg_nid);
					snd_hda_activate_path(codec, path, false, false);
				} else {
					codec_dbg(codec, "switch_input_src path nid 0x%02x   activate\n", dbg_nid);
					snd_hda_activate_path(codec, path, true, false);
				}
			}
			else {
				codec_dbg(codec, "switch_input_src path NULL\n");
			}
		}
	}

	codec_dbg(codec, "switch_input_src exit\n");
}

void cs_8409_set_headset_input_src(struct hda_codec *codec, bool headset)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || apple->headset_mic_configured == headset)
		return;
	switch_input_src(codec);
	apple->headset_mic_configured = headset;
}

static int read_gpio_status_check(struct hda_codec *codec);

static int cs_8409_real_config(struct hda_codec *codec);

static void setup_reset_and_clear(struct hda_codec *codec)
{
	codec_dbg(codec, "setup_reset_and_clear\n");
	snd_hda_double_reset(codec);
	cs8409_i2c_reset_cache(codec);
	hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);
}

static void init_read_all_nodes(struct hda_codec *codec)
{
	hda_nid_t nid;

	hda_set_node_power_state(codec, 0x22, AC_PWRST_D0);
	hda_set_node_power_state(codec, 0x22, AC_PWRST_D3);
	hda_set_node_power_state(codec, 0x23, AC_PWRST_D0);
	hda_set_node_power_state(codec, 0x23, AC_PWRST_D3);

	for (nid = 0x24; nid <= 0x45; nid++)
		snd_hda_codec_write(codec, nid, 0,
				    AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);

	snd_hda_codec_write(codec, 0x46, 0, AC_VERB_SET_BEEP_CONTROL, 0x00000000);
}

static void enable_i2c(struct hda_codec *codec)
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

static void init_for_node_vendor(struct hda_codec *codec)
{
        int coef_idx = 0x1a;

        codec_dbg(codec, "command init_for_node_vendor start\n");

        cs8409_vendor_coef_get_locked(codec, CS8409_DEV_CFG1);
        cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG1, 0x9008);

        cs8409_vendor_coef_get_locked(codec, CS8409_DEV_CFG2);
        cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG2, 0x0000);
        cs8409_vendor_coef_set_locked(codec, ASP1_SYNC_CTRL, 0x0000);
        cs8409_vendor_coef_set_locked(codec, ASP2_SYNC_CTRL, 0x0000);
        cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG3, 0x0000);

        cs8409_vendor_coef_set_locked(codec, ASP1_A_TX_CTRL1, 0x8000);

        while (coef_idx <= 0x57)
        {
                cs8409_vendor_coef_set_locked(codec, coef_idx, 0x8000);

                coef_idx++;
        }

        cs8409_vendor_coef_set_locked(codec, CS8409_BEEP_CFG, 0x0000);
        cs8409_vendor_coef_set_locked(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0x0000);
        cs8409_vendor_coef_set_locked(codec, CS8409_ASP1_INTRN_STS, 0x001f);
        cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_INTRN_STS, 0x001f);
        cs8409_vendor_coef_set_locked(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0x0000);

        codec_dbg(codec, "command init_for_node_vendor end\n");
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

static void determine_speaker_id(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model = apple ? apple->model : NULL;
	int i, retval;

	codec_dbg(codec, "command determine_speaker_id start\n");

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
		codec_dbg(codec,
			  "command determine_speaker_id gpio mask 0x%x data 0x%08x\n",
			  mask, retval);
	}

	codec_dbg(codec, "command determine_speaker_id end\n");
}

static void enable_GPIforUR(struct hda_codec *codec, int mask)
{
        codec_dbg(codec, "command enable_GPIforUR start\n");

        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, mask);

        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DIRECTION, 0x00000000);

        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_WAKE_MASK, 0x00000001);

        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_UNSOLICITED_RSP_MASK, 0x00000001);

        snd_hda_codec_write(codec, codec->core.afg, 0, 0x7f0, 0x000000b7);

        codec_dbg(codec, "command enable_GPIforUR end\n");
}

static void cs42l83_external_control_GPIO_clear_2(struct hda_codec *codec,int mask);
static void cs42l83_external_control_GPIO_set_2(struct hda_codec *codec,int mask);

static void cs42l83_external_control_GPIO(struct hda_codec *codec, int mask)
{
        codec_dbg(codec, "command cs42l83_external_control_GPIO start\n");

        cs42l83_external_control_GPIO_clear_2(codec,mask);

        cs42l83_external_control_GPIO_set_2(codec,mask);

        codec_dbg(codec, "command cs42l83_external_control_GPIO end\n");
}

static void cs42l83_external_control_GPIO_clear_2(struct hda_codec *codec,int mask)
{
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DIRECTION, 0x00000002);
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DATA, 0x00000000);
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, mask);
}

static void cs42l83_external_control_GPIO_set_2(struct hda_codec *codec,int mask)
{
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DIRECTION, 0x00000002);
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DATA, 0x00000002);
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, mask);
}

static void cs42l83_reset(struct hda_codec *codec)
{
        cs8409_i2c_reset_cache(codec);

        cs42l83_clear_irq_status_regs(codec, true);

        codec_dbg(codec, "command cs42l83_reset end\n");
}

static int cs42l83_device_id(struct hda_codec *codec)
{
        int retval_dev;
        int retval_rev;
        int ret_id;

        retval_dev = cs42l83_i2c_read(codec, CS42L42_DEVID_AB);
        if (retval_dev < 0)
                return retval_dev;
        retval_rev = cs42l83_i2c_read(codec, CS42L42_REVID);
        if (retval_rev < 0)
                return retval_rev;

        ret_id = ((retval_dev & 0xff) << 16) | (retval_rev & 0xff);

        codec_dbg(codec, "command cs42l83_device_id end\n");

        return ret_id;
}

static const struct cs8409_i2c_param cs42l83_inithw_clamp_mask_seq[] = {
	{ CS42L42_HS_CLAMP_DISABLE, 0x0001 },
	{ CS42L42_TSRS_PLUG_INT_MASK, 0x000f },
};

static const struct cs8409_i2c_param cs42l83_inithw_irq_mask_seq[] = {
	{ CS42L42_MIXER_ADC_VOL, 0x003f },
	{ CS42L42_DAC_CTL1, 0x0000 },
	{ CS42L42_HS_SWITCH_CTL, 0x00a6 },
	{ CS42L42_ADC_OVFL_INT_MASK, 0x0000 },
	{ CS42L42_MIXER_INT_MASK, 0x0000 },
	{ CS42L42_SRC_INT_MASK, 0x0000 },
	{ CS42L42_ASP_RX_INT_MASK, 0x0000 },
	{ CS42L42_ASP_TX_INT_MASK, 0x0000 },
};

static const struct cs8409_i2c_param cs42l83_inithw_vpmon_pll_mask_seq[] = {
	{ CS42L42_VPMON_INT_MASK, 0x0000 },
	{ CS42L42_PLL_LOCK_INT_MASK, 0x0000 },
};

static void cs42l83_inithw(struct hda_codec *codec)
{
        codec_dbg(codec, "command cs42l83_inithw start\n");

        cs42l83_i2c_read(codec, CS42L42_PWR_CTL3);
        cs42l83_i2c_write(codec, CS42L42_PWR_CTL3, 0x0022);

        cs42l83_i2c_bulk_write(codec, cs42l83_inithw_clamp_mask_seq,
                               ARRAY_SIZE(cs42l83_inithw_clamp_mask_seq));

        cs42l83_i2c_read(codec, CS42L42_CODEC_INT_MASK);
        cs42l83_i2c_write(codec, CS42L42_CODEC_INT_MASK, 0x0003);

        cs42l83_i2c_bulk_write(codec, cs42l83_inithw_irq_mask_seq,
                               ARRAY_SIZE(cs42l83_inithw_irq_mask_seq));

        cs42l83_i2c_read(codec, CS42L42_SRCPL_INT_MASK);
        cs42l83_i2c_write(codec, CS42L42_SRCPL_INT_MASK, 0x001a);

        cs42l83_i2c_bulk_write(codec, cs42l83_inithw_vpmon_pll_mask_seq,
                               ARRAY_SIZE(cs42l83_inithw_vpmon_pll_mask_seq));
        cs42l83_clear_irq_status_regs(codec, true);

        cs42l83_i2c_read(codec, CS42L42_PWR_CTL1);
        cs42l83_i2c_write(codec, CS42L42_PWR_CTL1, 0x00fe);
        cs_8409_apple_mute_hp(codec);

        cs42l83_i2c_read(codec, CS42L42_MIC_DET_CTL1);
        cs42l83_i2c_write(codec, CS42L42_MIC_DET_CTL1, 0x009f);

        codec_dbg(codec, "command cs42l83_inithw end\n");
}

static void setup_amp_gpio(struct hda_codec *codec,
                           const struct cs8409_apple_model *model)
{
        if (!model || !model->amp_gpio_mask)
                return;

        codec_dbg(codec, "command setup_amp_gpio start\n");
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DIRECTION,
                            model->amp_gpio_dir);
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DATA,
                            model->amp_gpio_data);
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK,
                            model->amp_gpio_mask);
        codec_dbg(codec, "command setup_amp_gpio end\n");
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

static void setup_amps_reset(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        const struct cs8409_apple_model *model = apple ? apple->model : NULL;
        int i;

        if (!model)
                return;

        switch (model->amp_type) {
        case CS8409_APPLE_AMP_MAX98706:
                for (i = 0; i < ARRAY_SIZE(model->amp_addrs); i++) {
                        setup_amp_gpio(codec, model);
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
                        setup_amp_gpio(codec, model);
                        cs8409_i2c_write_unpaged_seq(codec, model->amp_addrs[i],
                                                     tas5764_reset_seq,
                                                     ARRAY_SIZE(tas5764_reset_seq));
                }
                break;
        }
}

static void cs42l83_mic_detect(struct hda_codec *codec)
{
        int retval;
        int newval;

        int detect_standby = 0;

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);

        retval = cs42l83_i2c_read(codec, CS42L42_MIC_DET_CTL1);

        if (detect_standby)
                newval = (retval & 0x7f);
        else
                newval = (retval | 0x80);

        cs42l83_i2c_write(codec, CS42L42_MIC_DET_CTL1, 0x009f);

        codec_dbg(codec, "command cs42l83_mic_detect end\n");
}

static void cs42l83_tip_sense(struct hda_codec *codec, int invert)
{
        int retval;
        int newval1;
        int newval;

        retval = cs42l83_i2c_read(codec, CS42L42_TIPSENSE_CTL);

        newval1 = (retval & 0x1c);
        if (invert)
                newval = (newval1 | 0xe0);
        else
                newval = (newval1 | 0xc0);

        if (invert)
                cs42l83_i2c_write(codec, CS42L42_TIPSENSE_CTL, 0x00e0);
        else
                cs42l83_i2c_write(codec, CS42L42_TIPSENSE_CTL, 0x00c0);

        codec_dbg(codec, "command cs42l83_tip_sense end\n");
}

static int tdm_in_use(struct hda_codec *codec, int where_flag)
{
        int coef_ret;
        int coef_idx;

        codec_dbg(codec, "command tdmInUse start %d\n", where_flag);

        for (coef_idx = ASP1_A_TX_CTRL1; coef_idx <= 0x57; coef_idx++) {
                coef_ret = cs8409_vendor_coef_get_locked(codec, coef_idx);
                if ((short)coef_ret >= 0) {
                        codec_dbg(codec, "command tdmInUse 1 end %d\n", where_flag);
                        return 1;
                }
        }

        codec_dbg(codec, "command tdmInUse 0 end %d\n", where_flag);

        return 0;
}

static int cs42l83_headphone_sense(struct hda_codec *codec)
{
        int retval = 0;

        retval = cs42l83_i2c_read(codec, CS42L42_DET_STATUS1);

        codec_dbg(codec, "cs42l83_headphone_sense - 0x%04x\n", retval);

        return retval;
}

static int read_gpio_status_check(struct hda_codec *codec)
{
        int retval;

        retval = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DATA, 0x00000000);

        codec_dbg(codec, "command read_gpio_status_check %x\n", retval);

        return retval;
}

static void cs_8409_intmike_format_setup_enable(struct hda_codec *codec, int hda_format, int powered_down)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        const struct cs8409_apple_model *model = apple ? apple->model : NULL;

        if (!model)
                return;

        if (powered_down)
                hda_set_node_power_state(codec, model->intmike_adc_nid, AC_PWRST_D0);

        cs_8409_really_update_stream_format(codec, model->intmike_adc_nid, 1, 1, 0);

        if (powered_down)
                hda_set_node_power_state(codec, model->intmike_adc_nid, AC_PWRST_D3);

        cs8409_vendor_coef_update(codec, CS8409_DMIC_CFG,
                                  model->reg9_intmike_dmic_mo,
                                  model->reg9_intmike_dmic_mo);

        snd_hda_codec_write(codec, model->intmike_adc_nid, 0, AC_VERB_SET_CONNECT_SEL, 0x00000000);
}

static void cs_8409_volume_set(struct hda_codec *codec, hda_nid_t nid, int volume)
{
        int retgain;
        int newgain;

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x80) | (volume & 0x7f) | 0x6000;
                snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x80) | (volume & 0x7f) | 0x5000;
                snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }
}

static void cs_8409_volume_mute(struct hda_codec *codec, hda_nid_t nid)
{
        int retgain;
        int newgain;

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x7f) | 0x80 | 0x6000;
                snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x7f) | 0x80 | 0x5000;
                snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }
}

static void cs_8409_volume_unmute(struct hda_codec *codec, hda_nid_t nid)
{
        int retgain;
        int newgain;

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x7f) | 0x6000;
                snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x7f) | 0x5000;
                snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }
}

static void cs_8409_intmike_volume_set(struct hda_codec *codec, int volume)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (!apple || !apple->model)
                return;
        cs_8409_volume_set(codec, apple->model->intmike_adc_nid, volume);
}

static void cs_8409_linein_volume_set(struct hda_codec *codec, int volume)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (!apple || !apple->model)
                return;
        cs_8409_volume_set(codec, apple->model->linein_amp_nid, volume);
}

static void cs_8409_intmike_volume_unmute(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (!apple || !apple->model)
                return;
        cs_8409_volume_unmute(codec, apple->model->intmike_adc_nid);
}

static void cs_8409_linein_volume_unmute(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (!apple || !apple->model)
                return;
        cs_8409_volume_unmute(codec, apple->model->linein_amp_nid);
}

static void cs_8409_intmike_volume_mute(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (!apple || !apple->model)
                return;
        cs_8409_volume_mute(codec, apple->model->intmike_adc_nid);
}

static void cs_8409_linein_volume_mute(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (!apple || !apple->model)
                return;
        cs_8409_volume_mute(codec, apple->model->linein_amp_nid);
}

static void cs_8409_intmike_volume_setup(struct hda_codec *codec, int volume)
{
        int retgain;
        int newgain;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (!apple || !apple->model)
                return;

        retgain = snd_hda_codec_read(codec, apple->model->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x80) | (volume & 0x7f) | 0x6000;
                snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }

        retgain = snd_hda_codec_read(codec, apple->model->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x80) | (volume & 0x7f) | 0x5000;
                snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }

        retgain = snd_hda_codec_read(codec, apple->model->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x7f) | 0x80 | 0x6000;
                snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }

        retgain = snd_hda_codec_read(codec, apple->model->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x7f) | 0x80 | 0x5000;
                snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }

        retgain = snd_hda_codec_read(codec, apple->model->intmike_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x80) | (volume & 0x7f) | 0x6000;
                snd_hda_codec_write(codec, apple->model->intmike_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }

        retgain = snd_hda_codec_read(codec, apple->model->intmike_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x80) | (volume & 0x7f) | 0x5000;
                snd_hda_codec_write(codec, apple->model->intmike_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }
}

static void cs_8409_linein_volume_setup(struct hda_codec *codec, int volume)
{
        int retgain;
        int newgain;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (!apple || !apple->model)
                return;

        retgain = snd_hda_codec_read(codec, apple->model->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x80) | (volume & 0x7f) | 0x6000;
                snd_hda_codec_write(codec, apple->model->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x000060a7);
        }

        retgain = snd_hda_codec_read(codec, apple->model->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x80) | (volume & 0x7f) | 0x5000;
                snd_hda_codec_write(codec, apple->model->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }

        retgain = snd_hda_codec_read(codec, apple->model->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x7f) | 0x80 | 0x6000;
                snd_hda_codec_write(codec, apple->model->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }

        retgain = snd_hda_codec_read(codec, apple->model->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000);
        if ((unsigned int)retgain != (unsigned int)-1) {
                newgain = (retgain & 0x7f) | 0x80 | 0x5000;
                snd_hda_codec_write(codec, apple->model->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain);
        }

        snd_hda_codec_write(codec, apple->model->linein_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00006000);

        snd_hda_codec_write(codec, apple->model->linein_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00005000);
}

static void cs_8409_intmike_stream_on_nid(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        const struct cs8409_apple_model *model = apple ? apple->model : NULL;

        if (!model)
                return;

        cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL,
                                  model->reg82_intmike_dmic_scl,
                                  model->reg82_intmike_dmic_scl);
        snd_hda_codec_write(codec, model->intmike_nid, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000020);
}

static void cs_8409_intmike_format_setup_disable(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        const struct cs8409_apple_model *model = apple ? apple->model : NULL;

        if (!model)
                return;

        hda_set_node_power_state(codec, model->intmike_adc_nid, AC_PWRST_D0);
        snd_hda_codec_write(codec, model->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
        hda_set_node_power_state(codec, model->intmike_adc_nid, AC_PWRST_D3);
        snd_hda_codec_write(codec, model->intmike_adc_nid, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000);
        cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL,
                                  model->reg82_intmike_dmic_scl, 0);
        snd_hda_codec_write(codec, model->intmike_nid, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
}

static void cs_8409_linein_format_setup_disable(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        const struct cs8409_apple_model *model = apple ? apple->model : NULL;

        if (!model)
                return;

        hda_set_node_power_state(codec, model->linein_amp_nid, AC_PWRST_D0);
        snd_hda_codec_write(codec, model->linein_amp_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
        hda_set_node_power_state(codec, model->linein_amp_nid, AC_PWRST_D3);
        snd_hda_codec_write(codec, model->linein_amp_nid, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000);
        cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL,
                                  model->reg82_linein_dmic_scl, 0);
        snd_hda_codec_write(codec, model->linein_nid, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
}

static void cs_8409_intmike_stream_conn_off(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);

        hda_set_node_power_state(codec, apple->model->intmike_adc_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        hda_set_node_power_state(codec, apple->model->intmike_adc_nid, AC_PWRST_D3);

        cs8409_vendor_coef_update(codec, CS8409_DMIC_CFG, 0x0000, 0x0000);
}

static void cs_8409_linein_stream_conn_off(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        hda_set_node_power_state(codec, apple->model->linein_amp_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, apple->model->linein_amp_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        hda_set_node_power_state(codec, apple->model->linein_amp_nid, AC_PWRST_D3);

        cs8409_vendor_coef_update(codec, CS8409_DMIC_CFG, 0x0000, 0x0000);
}

static void cs_8409_intmike_stream_off_nid(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        hda_set_node_power_state(codec, apple->model->intmike_adc_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        hda_set_node_power_state(codec, apple->model->intmike_adc_nid, AC_PWRST_D3);
}

static void cs_8409_linein_stream_off_nid(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        hda_set_node_power_state(codec, apple->model->linein_amp_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, apple->model->linein_amp_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        hda_set_node_power_state(codec, apple->model->linein_amp_nid, AC_PWRST_D3);
}

static void cs_8409_intmike_volume_mute_nouse(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x000060b3);
        snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x000050b3);
}

static void cs_8409_linein_volume_mute_nouse(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        snd_hda_codec_write(codec, apple->model->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x000060b3);
        snd_hda_codec_write(codec, apple->model->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x000050b3);
}

static void cs_8409_intmike_volume_unmute_nouse(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00006033);
        snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00005033);
}

static void cs_8409_linein_volume_unmute_nouse(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        snd_hda_codec_write(codec, apple->model->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00006033);
        snd_hda_codec_write(codec, apple->model->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00005033);
}

static void cs_8409_setup_TDM_sample_rate(struct hda_codec *codec)
{
        cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0380 | 0x0200, 0x0200);

        cs8409_vendor_coef_update(codec, CS8409_ASP1_CLK_CTRL3, 0x0007 | 0x0001, 0x0001);
        cs8409_vendor_coef_update(codec, CS8409_ASP1_CLK_CTRL2, 0x01ff | 0x08ff, 0x08ff);
}

static void cs_8409_setup_TDM_proper_amps12(struct hda_codec *codec)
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

        tdm_in_use(codec, 1);

        cs8409_vendor_coef_set_locked(codec, CS8409_ASP1_INTRN_STS, 0x001f);
        cs8409_vendor_coef_update(codec, CS8409_ASP_UNS_RESP_MASK, 0x400f, 0x400f);
        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6);
}

static void cs_8409_setup_TDM_amps12(struct hda_codec *codec, int setrate, int nullformat)
{
        int retval;

        if (nullformat) {
                snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_STREAM_FORMAT, 0x00004033);
                snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
        } else {
                cs_8409_really_update_stream_format(codec, 0x02, 1, 2, 0);
        }

        cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0, 0);

        if (setrate)
                cs_8409_setup_TDM_sample_rate(codec);

        cs_8409_setup_TDM_proper_amps12(codec);

        retval = snd_hda_codec_read(codec, 0x24, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000);
        snd_hda_codec_write(codec, 0x24, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000040);
}

static void play_setup_TDM_amps12(struct hda_codec *codec, int setrate)
{
        cs_8409_setup_TDM_amps12(codec, setrate, 0);
}

static void cs_8409_setup_amp_max(struct hda_codec *codec, u8 amp_address,
				  unsigned int amp_volume, unsigned int channel);
static void cs_8409_setup_amp_ssm3(struct hda_codec *codec, u8 amp_address,
				   unsigned int amp_volume, unsigned int channel);
static void cs_8409_setup_amp_tas576(struct hda_codec *codec, u8 amp_address,
				     unsigned int amp_volume, unsigned int channel,
				     int amp_enable);

static void cs_8409_setup_amp_pair(struct hda_codec *codec, unsigned int pair_idx,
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
		cs_8409_setup_amp_max(codec, addr0, 0x01, ch0);
		cs_8409_setup_amp_max(codec, addr1, 0x01, ch1);
		break;
	case CS8409_APPLE_AMP_SSM3515:
		cs_8409_setup_amp_ssm3(codec, addr0, 0x48, ch0);
		cs_8409_setup_amp_ssm3(codec, addr1, 0x48, ch1);
		break;
	case CS8409_APPLE_AMP_TAS5764: {
		unsigned int vol = apple->spk_mute[pair_idx] ? 0x00 : apple->spk_vol[pair_idx];

		cs_8409_setup_amp_tas576(codec, addr0, vol, ch0, amps_enable);
		cs_8409_setup_amp_tas576(codec, addr1, vol, ch1, amps_enable);
		break;
	}
	}
}

static void cs_8409_setup_amps12(struct hda_codec *codec, int amps_enable)
{
	cs_8409_setup_amp_pair(codec, 0, amps_enable);
}

static void play_setup_amps12(struct hda_codec *codec)
{
	cs_8409_setup_amps12(codec, 1);
}

static void cs_8409_setup_TDM_proper_amps34(struct hda_codec *codec)
{
        cs8409_vendor_coef_get_locked(codec, ASP1_B_TX_CTRL1);
        cs8409_vendor_coef_set_locked(codec, ASP1_B_TX_CTRL1, 0x0840);
        cs8409_vendor_coef_get_locked(codec, ASP1_B_TX_CTRL2);
        cs8409_vendor_coef_set_locked(codec, ASP1_B_TX_CTRL2, 0x0860);

        tdm_in_use(codec, 2);

        cs8409_vendor_coef_set_locked(codec, CS8409_ASP1_INTRN_STS, 0x001f);
        cs8409_vendor_coef_update(codec, CS8409_ASP_UNS_RESP_MASK, 0x400f, 0x400f);
        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6);
}

static void cs_8409_setup_TDM_amps34(struct hda_codec *codec, int nullformat)
{
        int retval;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (nullformat)
        {
                snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_STREAM_FORMAT, 0x00004033);
                snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000002);
        }
        else
        {
                codec_dbg(codec, "cs_8409_setup_TDM_amps34: stream channels %d\n", apple->stream_channels);
                if (apple->stream_channels == 2)
                        cs_8409_really_update_stream_format(codec, 0x03, 1, 2, 0);
                else
                        cs_8409_really_update_stream_format(codec, 0x03, 1, 2, 2);
        }

        cs_8409_setup_TDM_proper_amps34(codec);

        retval = snd_hda_codec_read(codec, 0x25, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000);
        snd_hda_codec_write(codec, 0x25, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000040);
}

static void play_setup_TDM_amps34(struct hda_codec *codec)
{
        cs_8409_setup_TDM_amps34(codec, 0);
}

static void cs_8409_setup_amps34(struct hda_codec *codec, int amps_enable)
{
	cs_8409_setup_amp_pair(codec, 1, amps_enable);
}

static void play_setup_amps34(struct hda_codec *codec)
{
	cs_8409_setup_amps34(codec, 1);
}

static void cs_8409_sync_converters_on(struct hda_codec *codec, int nullformat)
{
        unsigned int conv2;
        unsigned int conv3;

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);

        conv2 = snd_hda_codec_read(codec, 0x02, 0, AC_VERB_GET_CONV, 0);
        snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        cs8409_vendor_coef_set_locked(codec, ASP1_SYNC_CTRL, 0x0001);

        conv3 = snd_hda_codec_read(codec, 0x03, 0, AC_VERB_GET_CONV, 0);
        snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        cs8409_vendor_coef_set_locked(codec, ASP1_SYNC_CTRL, 0x0003);

        if (nullformat)
        {
                snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
                snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000002);
        }
        else
        {
                if ((int)conv2 >= 0)
                        snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, conv2 & 0xff);
                if ((int)conv3 >= 0)
                        snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, conv3 & 0xff);
        }
}

static void play_sync_converters_on(struct hda_codec *codec)
{
        cs_8409_sync_converters_on(codec, 0);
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

static void cs_8409_setup_amp_max(struct hda_codec *codec, u8 amp_address,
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

static void cs_8409_setup_amp_ssm3(struct hda_codec *codec, u8 amp_address,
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

static void cs_8409_setup_amp_tas576(struct hda_codec *codec, u8 amp_address,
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

static void cs_8409_sync_converters_off(struct hda_codec *codec, int nullformat)
{
        unsigned int conv2;
        unsigned int conv3;

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);

        conv2 = snd_hda_codec_read(codec, 0x02, 0, AC_VERB_GET_CONV, 0);
        snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        cs8409_vendor_coef_set_locked(codec, ASP1_SYNC_CTRL, 0x0002);

        conv3 = snd_hda_codec_read(codec, 0x03, 0, AC_VERB_GET_CONV, 0);
        snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        cs8409_vendor_coef_set_locked(codec, ASP1_SYNC_CTRL, 0x0000);

        cs8409_vendor_coef_get_locked(codec, ASP1_SYNC_CTRL);
        cs8409_vendor_coef_get_locked(codec, ASP2_SYNC_CTRL);

        cs8409_vendor_coef_set_locked(codec, CS8409_DEV_CFG2, 0x0220);

        if (nullformat)
        {
                snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
                snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
        }
        else
        {
                if ((int)conv2 >= 0)
                        snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, conv2 & 0xff);
                if ((int)conv3 >= 0)
                        snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, conv3 & 0xff);
        }
}

static void playstop_sync_converters_off(struct hda_codec *codec)
{
        cs_8409_sync_converters_off(codec, 0);
}

static void cs_8409_disable_amp_max(struct hda_codec *codec, u8 amp_address);
static void cs_8409_disable_amp_ssm3(struct hda_codec *codec, u8 amp_address);
static void cs_8409_disable_amp_tas576(struct hda_codec *codec, u8 amp_address);

static void cs_8409_disable_amp_pair(struct hda_codec *codec, unsigned int pair_idx)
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
		cs_8409_disable_amp_max(codec, addr0);
		cs_8409_disable_amp_max(codec, addr1);
		break;
	case CS8409_APPLE_AMP_SSM3515:
		cs_8409_disable_amp_ssm3(codec, addr0);
		cs_8409_disable_amp_ssm3(codec, addr1);
		break;
	case CS8409_APPLE_AMP_TAS5764:
		cs_8409_disable_amp_tas576(codec, addr0);
		cs_8409_disable_amp_tas576(codec, addr1);
		break;
	}
}

static void cs_8409_disable_amps12(struct hda_codec *codec)
{
	cs_8409_disable_amp_pair(codec, 0);
}

static void playstop_disable_amps12(struct hda_codec *codec)
{
        cs_8409_disable_amps12(codec);
}

static void cs_8409_disable_TDM_proper_amps12(struct hda_codec *codec)
{
        cs8409_vendor_coef_get_locked(codec, ASP1_A_TX_CTRL1);
        cs8409_vendor_coef_set_locked(codec, ASP1_A_TX_CTRL1, 0x8800);
        cs8409_vendor_coef_get_locked(codec, ASP1_A_TX_CTRL2);
        cs8409_vendor_coef_set_locked(codec, ASP1_A_TX_CTRL2, 0x8820);

        tdm_in_use(codec, 30);

        cs8409_vendor_coef_set_locked(codec, CS8409_ASP1_INTRN_STS, 0x001f);
        cs8409_vendor_coef_update(codec, CS8409_ASP_UNS_RESP_MASK, 0, 0);
        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6);
}

static void cs_8409_disable_TDM_amps12(struct hda_codec *codec)
{
        int retval;

        cs_8409_disable_TDM_proper_amps12(codec);

        snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000);

        retval = snd_hda_codec_read(codec, 0x24, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000);
        snd_hda_codec_write(codec, 0x24, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
}

static void playstop_disable_TDM_amps12(struct hda_codec *codec)
{
        cs_8409_disable_TDM_amps12(codec);
}

static void cs_8409_disable_amps34(struct hda_codec *codec)
{
	cs_8409_disable_amp_pair(codec, 1);
}

static void playstop_disable_amps34(struct hda_codec *codec)
{
        cs_8409_disable_amps34(codec);
}

static void cs_8409_disable_TDM_proper_amps34(struct hda_codec *codec)
{
        cs8409_vendor_coef_get_locked(codec, ASP1_B_TX_CTRL1);
        cs8409_vendor_coef_set_locked(codec, ASP1_B_TX_CTRL1, 0x8840);
        cs8409_vendor_coef_get_locked(codec, ASP1_B_TX_CTRL2);
        cs8409_vendor_coef_set_locked(codec, ASP1_B_TX_CTRL2, 0x8860);
        cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0x5400, 0x0000);
        cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0020, 0);

        tdm_in_use(codec, 40);

        cs8409_vendor_coef_set_locked(codec, CS8409_ASP_UNS_RESP_MASK, 0x0000);
        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00000000);
}

static void cs_8409_disable_TDM_amps34(struct hda_codec *codec)
{
        int retval;

        cs_8409_disable_TDM_proper_amps34(codec);

        snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000);

        retval = snd_hda_codec_read(codec, 0x25, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000);
        snd_hda_codec_write(codec, 0x25, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
}

static void playstop_disable_TDM_amps34(struct hda_codec *codec)
{
        cs_8409_disable_TDM_amps34(codec);
}

static void cs_8409_disable_amp_max(struct hda_codec *codec, u8 amp_address)
{
        cs8409_i2c_write_unpaged(codec, amp_address, MAX98706_GLOBAL_EN, 0x0000);
        cs8409_i2c_read_unpaged(codec, amp_address, MAX98706_IRQ_STATUS);
        cs8409_i2c_read_unpaged(codec, amp_address, MAX98706_IRQ_STATE);
        cs8409_i2c_read_unpaged(codec, amp_address, MAX98706_IRQ_CLEAR);
}

static void cs_8409_disable_amp_ssm3(struct hda_codec *codec, u8 amp_address)
{
        cs8409_i2c_write_unpaged(codec, amp_address, SSM3515_PWR_CTRL, 0x0001);
}

static void cs_8409_disable_amp_tas576(struct hda_codec *codec, u8 amp_address)
{
        cs8409_i2c_read_unpaged(codec, amp_address, TAS5764_POWER_CTRL);
        cs8409_i2c_write_unpaged(codec, amp_address, TAS5764_POWER_CTRL, 0x00fc);
}

static void cs_8409_inputs_power_nids_on(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        hda_set_node_power_state(codec, apple->model->intmike_adc_nid, AC_PWRST_D0);
        hda_set_node_power_state(codec, apple->model->linein_amp_nid, AC_PWRST_D0);
}

static void cs_8409_inputs_power_nids_off(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        hda_set_node_power_state(codec, apple->model->intmike_adc_nid, AC_PWRST_D3);
        hda_set_node_power_state(codec, apple->model->linein_amp_nid, AC_PWRST_D3);
}

static void cs_8409_plugin_handle_detect(struct hda_codec *codec);

static void cs_8409_headset_amp_format_setup_disable(struct hda_codec *codec, int full);

static void cs43l83_headset_amp_format_setup(struct hda_codec *codec, int set_stream_id, int full);

static void cs_8409_external_device_unsolicited_response(struct hda_codec *codec, int skipcheck, int perform);

static void cs_8409_perform_external_device_unsolicited_responses(struct hda_codec *codec);

static void cs_8409_plugin_complete_detect(struct hda_codec *codec, int unplug);

static void cs_8409_intmike_linein_disable(struct hda_codec *codec);

static void cs42l83_headset_play_setup_on(struct hda_codec *codec);

static void cs42l83_headset_mike_format_setup_enable(struct hda_codec *codec, int nullformat, int full);

static void cs_8409_headset_mike_buttons_enable(struct hda_codec *codec);

static void cs_8409_check_status(struct hda_codec *codec, int msleeptim, int trycount);

static int cs_8409_wait_for_interrupt(struct hda_codec *codec, int msleeptim, int trycount);

static void cs_8409_headplay_real(struct hda_codec *codec, bool enable_output);

static void cs_8409_headcapture_real(struct hda_codec *codec);

static int cs_8409_boot_setup_real(struct hda_codec *codec)
{
        int headset_on_boot = 0, retval;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        const struct cs8409_apple_model *model;

        if (!apple || !apple->model)
                return -ENODEV;
        model = apple->model;

        codec_dbg(codec, "command cs_8409_boot_setup_real start\n");

        setup_reset_and_clear(codec);

        init_read_all_nodes(codec);
        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);
        init_for_node_vendor(codec);

        determine_speaker_id(codec);

        enable_i2c(codec);

        enable_GPIforUR(codec, model->gpio_ur_mask);

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);
        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);

        cs42l83_external_control_GPIO(codec, model->cs42l83_reset_mask);

        cs42l83_reset(codec);

        cs42l83_external_control_GPIO(codec, model->cs42l83_reset_mask);

        cs42l83_device_id(codec);

        cs42l83_inithw(codec);

        setup_amps_reset(codec);

        retval = read_gpio_status_check(codec);

        cs42l83_mic_detect(codec);

        cs42l83_tip_sense(codec, model->tip_sense_invert);

        cs42l83_plugin_interrupt_setup(codec);

        retval = cs42l83_headphone_sense(codec);
        codec_dbg(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval,
                  (retval >= 0 && (retval & 0x80)) ? "plugged in" : "not plugged in");

        if (retval >= 0 && (retval & 0x80))
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real headphone ALREADY PLUGGED IN!!\n");
                headset_on_boot = 1;
        }

        cs_8409_store_stream_format(codec, apple->model->intmike_adc_nid, 0, 0x4031);

        cs_8409_intmike_format_setup_enable(codec, 0x4031, 1);
        cs_8409_intmike_volume_setup(codec, 0x27);
        cs_8409_intmike_stream_on_nid(codec);

        cs_8409_really_update_stream_format(codec, apple->model->intmike_adc_nid, 1, 0, 0);

        cs_8409_linein_volume_setup(codec, 0x27);
        cs_8409_linein_format_setup_disable(codec);

        cs_8409_intmike_stream_conn_off(codec);

        cs_8409_linein_stream_conn_off(codec);

        cs_8409_intmike_stream_off_nid(codec);

        cs_8409_linein_stream_off_nid(codec);

        cs_8409_intmike_volume_mute_nouse(codec);

        cs_8409_linein_volume_mute_nouse(codec);

        cs_8409_intmike_volume_unmute_nouse(codec);

        cs_8409_linein_volume_unmute_nouse(codec);

        if (headset_on_boot)
        {
                apple->block_unsol = 1;

                cs43l83_headset_amp_format_setup(codec, 0, 0);

                cs42l83_configure_int_mclk(codec);

                cs42l83_power_onoff(codec, 1);

                cs42l83_configure_serial_port(codec);

                cs42l83_output_set_input_sample_rate(codec);

                cs42l83_setup_audio_output(codec);

                cs42l83_buffers_onoff(codec, 1);

                cs42l83_buffers_onoff(codec, 0);

                cs42l83_power_onoff(codec, 0);

                cs_8409_headset_amp_format_setup_disable(codec, 1);

                cs43l83_headset_amp_format_setup(codec, 0, 1);
                cs43l83_headset_amp_format_setup(codec, 1, 0);

                cs42l83_configure_int_mclk(codec);

                cs42l83_power_onoff(codec, 1);

                cs42l83_configure_serial_port(codec);

                cs42l83_output_set_input_sample_rate(codec);

                cs42l83_setup_audio_output(codec);

                cs42l83_buffers_onoff(codec, 1);

                retval = cs42l83_headphone_sense(codec);
                codec_dbg(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, (retval >= 0 && (retval & 0x80)) ? "plugged in" : "not plugged in");

                if (retval >= 0 && (retval & 0x80))
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real headphone still plugged in!!\n");

                        cs_8409_check_status(codec, 10, 10);

                        apple->headset_phase = 1;
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot headphone REMOVED - UNIMPLEMENTED!!\n");
                }

                cs_8409_external_device_unsolicited_response(codec, 1, 0);

                retval = cs42l83_headphone_sense(codec);
                codec_dbg(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, (retval >= 0 && (retval & 0x80)) ? "plugged in" : "not plugged in");

                if (retval >= 0 && (retval & 0x80))
                {
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot headphone REMOVED 2 - UNIMPLEMENTED!!\n");
                }

                retval = cs42l83_headphone_sense(codec);
                codec_dbg(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, (retval >= 0 && (retval & 0x80)) ? "plugged in" : "not plugged in");

                if (retval >= 0 && (retval & 0x80))
                {
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot headphone REMOVED 3 - UNIMPLEMENTED!!\n");
                }

                retval = cs42l83_headphone_sense(codec);
                codec_dbg(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, (retval >= 0 && (retval & 0x80)) ? "plugged in" : "not plugged in");

                if (retval >= 0 && (retval & 0x80))
                {
                        cs_8409_plugin_handle_detect(codec);
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot headphone REMOVED 4 - UNIMPLEMENTED!!\n");
                }

                retval = cs42l83_headphone_sense(codec);
                codec_dbg(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, (retval >= 0 && (retval & 0x80)) ? "plugged in" : "not plugged in");

                if (retval >= 0 && (retval & 0x80))
                {
                        retval = read_gpio_status_check(codec);

                        retval = read_gpio_status_check(codec);

                        retval = read_gpio_status_check(codec);

                        retval = read_gpio_status_check(codec);
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot headphone REMOVED 5 - UNIMPLEMENTED!!\n");
                }

                cs_8409_plugin_complete_detect(codec, 1);

                retval = cs_8409_wait_for_interrupt(codec, 1, 50);

                if (retval)
                        cs_8409_external_device_unsolicited_response(codec, 1, 1);
                else
                        dev_warn(hda_codec_dev(codec), "cs_8409_boot_setup_real boot - headset detect - FAILED TO GET INTERRUPT!!\n");

                if (apple->have_mike)
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot - end of headset detect - ready for button detect\n");

                        retval = cs_8409_wait_for_interrupt(codec, 4, 50);

                        if (retval)
                                cs_8409_external_device_unsolicited_response(codec, 1, 1);
                        else
                                dev_warn(hda_codec_dev(codec), "cs_8409_boot_setup_real boot - button detect - FAILED TO GET INTERRUPT!!\n");

                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot - end of button detect\n");
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot - end of headset detect - NO BUTTONS\n");
                }

                retval = cs42l83_headphone_sense(codec);
                codec_dbg(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, (retval >= 0 && (retval & 0x80)) ? "plugged in" : "not plugged in");

                if (retval >= 0 && (retval & 0x80))
                {
                        if (apple->have_mike)
                        {
                                cs_8409_intmike_linein_disable(codec);

                                cs42l83_headset_mike_format_setup_enable(codec, 0, 1);

                                cs42l83_input_set_output_sample_rate(codec);

                                cs42l83_mike_setup_audio_input(codec);

                                cs42l83_mike_enable(codec);

                                cs42l83_headset_mike_pin_enable(codec);

                                cs_8409_set_headset_input_src(codec, true);

                                cs_8409_headset_mike_buttons_enable(codec);

                                retval = cs_8409_wait_for_interrupt(codec, 1, 20);

                                if (retval)
                                        cs_8409_external_device_unsolicited_response(codec, 1, 1);
                                else
                                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot - button press response - no interrupts\n");
                        }
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot headphone REMOVED 6 - UNIMPLEMENTED!!\n");
                }

                if (!apple->playing)
                        cs_8409_apple_mute_hp(codec);

                apple->block_unsol = 0;

                dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot CURRENT IMPLEMENTATION END!!\n");
        }
        else
        {
                cs_8409_setup_TDM_amps12(codec, 1, 1);

                cs_8409_setup_amps12(codec, 0);

                cs_8409_setup_TDM_amps34(codec,  1);

                cs_8409_setup_amps34(codec, 0);

                cs_8409_sync_converters_on(codec, 1);

                cs_8409_sync_converters_off(codec, 1);

                cs_8409_disable_amps12(codec);

                cs_8409_disable_TDM_amps12(codec);

                cs_8409_disable_amps34(codec);

                cs_8409_disable_TDM_amps34(codec);

                if (0)
                {
                        cs_8409_setup_TDM_amps12(codec, 1, 1);

                        cs_8409_disable_amps12(codec);

                        cs_8409_setup_TDM_amps34(codec, 1);

                        cs_8409_disable_amps34(codec);

                        cs_8409_sync_converters_on(codec, 1);

                        cs_8409_setup_TDM_amps12(codec, 1, 1);

                        cs_8409_setup_amps12(codec, 0);

                        cs_8409_setup_TDM_amps34(codec, 1);

                        cs_8409_setup_amps34(codec, 0);

                        cs_8409_sync_converters_on(codec, 1);

                        cs_8409_sync_converters_off(codec, 1);

                        cs_8409_disable_amps12(codec);

                        cs_8409_disable_TDM_amps12(codec);

                        cs_8409_disable_amps34(codec);

                        cs_8409_disable_TDM_amps34(codec);
                }

                cs_8409_intmike_volume_unmute_nouse(codec);

                cs_8409_linein_volume_unmute_nouse(codec);

                cs_8409_intmike_volume_unmute_nouse(codec);

                cs_8409_linein_volume_unmute_nouse(codec);

                cs_8409_inputs_power_nids_off(codec);

                retval = read_gpio_status_check(codec);

                retval = read_gpio_status_check(codec);

                retval = read_gpio_status_check(codec);

                retval = cs42l83_headphone_sense(codec);
                codec_dbg(codec, "cs_8409_boot_setup_real headphone sense 1 0x%x %s\n", retval, (retval >= 0 && (retval & 0x80)) ? "plugged in" : "not plugged in");

                cs_8409_intmike_volume_unmute_nouse(codec);

                cs_8409_linein_volume_unmute_nouse(codec);

                cs_8409_intmike_volume_unmute_nouse(codec);

                cs_8409_linein_volume_unmute_nouse(codec);

                retval = cs42l83_headphone_sense(codec);
                codec_dbg(codec, "cs_8409_boot_setup_real headphone sense 2 0x%x %s\n", retval, (retval >= 0 && (retval & 0x80)) ? "plugged in" : "not plugged in");

                retval = cs42l83_headphone_sense(codec);
                codec_dbg(codec, "cs_8409_boot_setup_real headphone sense 3 0x%x %s\n", retval, (retval >= 0 && (retval & 0x80)) ? "plugged in" : "not plugged in");

                cs_8409_really_update_stream_format(codec, apple->model->intmike_adc_nid, 1, 0, 0);

                cs_8409_linein_volume_setup(codec, 0x27);

                cs_8409_linein_format_setup_disable(codec);

                cs_8409_intmike_stream_conn_off(codec);

                cs_8409_linein_stream_conn_off(codec);

                cs_8409_intmike_stream_off_nid(codec);

                cs_8409_linein_stream_off_nid(codec);

                cs_8409_volume_set(codec, apple->model->intmike_adc_nid, 0x33);

                cs_8409_volume_set(codec, apple->model->linein_amp_nid, 0x33);
        }

        codec_dbg(codec, "command cs_8409_boot_setup_real end\n");

        return 0;
}

static void cs_8409_play_real(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        apple->block_unsol = 1;

        codec_dbg(codec, "command cs_8409_play_real start\n");

        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);

        play_setup_TDM_amps12(codec, 1);

        play_setup_amps12(codec);

        play_setup_TDM_amps34(codec);

        play_setup_amps34(codec);

        play_sync_converters_on(codec);

        cs_8409_perform_external_device_unsolicited_responses(codec);

        apple->block_unsol = 0;

        codec_dbg(codec, "command cs_8409_play_real end\n");
}

static void cs_8409_amps_disable_streaming(struct hda_codec *codec)
{
        codec_dbg(codec, "cs_8409_amps_disable_streaming start\n");

        playstop_sync_converters_off(codec);

        playstop_disable_amps12(codec);

        playstop_disable_TDM_amps12(codec);

        playstop_disable_amps34(codec);

        playstop_disable_TDM_amps34(codec);

        playstop_disable_amps12(codec);

        playstop_disable_amps34(codec);

        codec_dbg(codec, "cs_8409_amps_disable_streaming end\n");
}

static void cs_8409_playstop_real(struct hda_codec *codec)
{
        struct cs8409_spec *spec = codec->spec;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        apple->block_unsol = 1;

        codec_dbg(codec, "command cs_8409_playstop_real start\n");

        cs_8409_amps_disable_streaming(codec);

        if (!apple->capturing) {
                if (spec) {
                        cancel_delayed_work_sync(&spec->i2c_clk_work);
                        cs8409_disable_i2c_clock(codec);
                }
                hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D3);

                cs_8409_inputs_power_nids_off(codec);
        }

        cs_8409_perform_external_device_unsolicited_responses(codec);

        apple->block_unsol = 0;

        codec_dbg(codec, "command cs_8409_playstop_real end\n");
}

static void cs_8409_capture_real(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        apple->block_unsol = 1;

        codec_dbg(codec, "command cs_8409_capture_real start\n");

        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);

        cs_8409_inputs_power_nids_on(codec);

        cs_8409_intmike_format_setup_enable(codec, 0x4031, 0);

        cs_8409_intmike_volume_setup(codec, 0x27);
        cs_8409_intmike_stream_on_nid(codec);

        cs_8409_intmike_volume_unmute(codec);
        cs_8409_linein_volume_unmute(codec);

        cs_8409_perform_external_device_unsolicited_responses(codec);

        apple->block_unsol = 0;

        codec_dbg(codec, "command cs_8409_capture_real end\n");
}

static void cs_8409_intmike_stream_reset_nid_on(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        hda_set_node_power_state(codec, apple->model->intmike_adc_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000010);
}

static void cs_8409_linein_stream_reset_nid_off(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        hda_set_node_power_state(codec, apple->model->linein_amp_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, apple->model->linein_amp_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
}

static void cs_8409_capturestop_real(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        apple->block_unsol = 1;

        codec_dbg(codec, "command cs_8409_capturestop_real start\n");

        cs_8409_intmike_stream_conn_off(codec);
        cs_8409_linein_stream_conn_off(codec);

        cs_8409_intmike_stream_reset_nid_on(codec);
        cs_8409_linein_stream_reset_nid_off(codec);

        cs_8409_intmike_volume_set(codec, 0x27);
        cs_8409_intmike_volume_mute(codec);

	cs_8409_volume_set(codec, apple->model->intmike_nid, 0x00);

        cs_8409_intmike_format_setup_disable(codec);

        cs_8409_linein_volume_set(codec, 0x27);
        cs_8409_linein_volume_mute(codec);

	cs_8409_volume_set(codec, apple->model->linein_nid, 0x00);

        cs_8409_linein_format_setup_disable(codec);

        cs_8409_inputs_power_nids_off(codec);

        cs_8409_perform_external_device_unsolicited_responses(codec);

        apple->block_unsol = 0;

        codec_dbg(codec, "command cs_8409_capturestop_real end\n");
}

static int cs_8409_read_status_and_clear_interrupt(struct hda_codec *codec);
static int cs42l83_disambiguate_ur_from_int(struct hda_codec *codec);
static void cs_8409_interrupt_action(struct hda_codec *codec, int int_response);

static void cs_8409_external_device_unsolicited_response(struct hda_codec *codec, int skipcheck, int perform)
{
        int retval;
        int retval_int;
        int ret_disambig;
        int int_response;
        int int_masked;
        int intcnt = 0;

        if (!skipcheck) {
                retval = read_gpio_status_check(codec);

                if ((retval & 0x01) == 0x01)
                {
                        codec_dbg(codec, "cs_8409_external_device_unsolicited_response - interrupt clear\n");
                        return;
                }

                codec_dbg(codec, "cs_8409_external_device_unsolicited_response - interrupt set\n");
        }

        retval_int = cs_8409_read_status_and_clear_interrupt(codec);

        ret_disambig = cs42l83_disambiguate_ur_from_int(codec);

        codec_dbg(codec, "cs_8409_external_device_unsolicited_response - UNSOL interrupt 0x%08x\n",retval_int);

        codec_dbg(codec, "cs_8409_external_device_unsolicited_response - UNSOL disambig  0x%08x\n",ret_disambig);

        int_masked = (ret_disambig & retval_int);

        codec_dbg(codec, "cs_8409_external_device_unsolicited_response - UNSOL masked    0x%08x\n",int_masked);

        int_response = ((~ret_disambig) & retval_int);

        codec_dbg(codec, "cs_8409_external_device_unsolicited_response - UNSOL unmasked  0x%08x\n",int_response);

        intcnt = hweight_long(int_response);

        codec_dbg(codec, "cs_8409_external_device_unsolicited_response - UNSOL number interrupt actions %d\n", intcnt);

        if (int_response != 0) {
                if (perform)
                        cs_8409_interrupt_action(codec, int_response);
        }
        else
                codec_dbg(codec, "cs_8409_external_device_unsolicited_response - UNSOL NO unmasked interrupt\n");

        return;
}

static void cs_8409_check_status(struct hda_codec *codec, int msleeptim, int trycount)
{
        int retval = 0;
        int loopcnt = 0;

        codec_dbg(codec, "cs_8409_check_status start\n");

        while (loopcnt < trycount)
        {
                retval = read_gpio_status_check(codec);

                codec_dbg(codec, "cs_8409_check_status - status 0x%08x\n",retval);

                msleep(msleeptim);

                loopcnt++;
        }
        codec_dbg(codec, "cs_8409_check_status end\n");
}

static int cs_8409_wait_for_interrupt(struct hda_codec *codec, int msleeptim, int trycount)
{
        int retval = 0;
        int loopcnt = 0;

        codec_dbg(codec, "cs_8409_wait_for_interrupt start\n");

        while (loopcnt < trycount)
        {
                retval = read_gpio_status_check(codec);

                codec_dbg(codec, "cs_8409_wait_for_interrupt - status 0x%08x\n",retval);

                if ((retval & 0x01) != 0x01)
                {
                        codec_dbg(codec, "cs_8409_wait_for_interrupt - interrupt %d set\n",loopcnt);
                        return 1;
                }

                msleep(msleeptim);

                loopcnt++;
        }
        codec_dbg(codec, "cs_8409_wait_for_interrupt end\n");

        return 0;
}

static int cs42l83_read_status_and_clear_interrupt(struct hda_codec *codec);

static int cs_8409_read_status_and_clear_interrupt(struct hda_codec *codec)
{
        int retval = 0;
        int retint = 0;
        int status = 0;
        int loopmax = 11;
        int loopcnt = 0;

        codec_dbg(codec, "cs_8409_read_status_and_clear_interrupt start\n");

        retval = read_gpio_status_check(codec);

        if ((retval & 0x01) == 0x01)
        {
                codec_dbg(codec, "cs_8409_read_status_and_clear_interrupt - interrupt %d clear\n",loopcnt);
                return 0;
        }

        while (1)
        {
                status = cs42l83_read_status_and_clear_interrupt(codec);
                retint |= status;

                codec_dbg(codec, "cs_8409_read_status_and_clear_interrupt - UNSOL status 0x%08x accum 0x%08x\n",
                          status, retint);

                retval = read_gpio_status_check(codec);

                if (loopcnt >= loopmax)
                {
                        dev_warn(hda_codec_dev(codec), "cs_8409_read_status_and_clear_interrupt - ERROR - max count exceeded\n");
                        break;
                }

                loopcnt++;

                if ((retval & 0x01) == 0x01)
                {
                        codec_dbg(codec, "cs_8409_read_status_and_clear_interrupt - interrupt %d clear\n",loopcnt);
                        break;
                }

                msleep(10);
        }

        codec_dbg(codec, "cs_8409_read_status_and_clear_interrupt 0x%08x end\n",retint);

        return retint;
}

static int cs42l83_read_status_and_clear_interrupt(struct hda_codec *codec)
{
        int retval;
        int retval_det1;
        int retval_det2;
        int retval_cdc;

        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);

        codec_dbg(codec, "cs42l83_read_status_and_clear_interrupt start\n");

        retval_det1 = cs42l83_i2c_read(codec, CS42L83_DET_INT1_STATUS);

        retval_det2 = cs42l83_i2c_read(codec, CS42L83_DET_INT2_STATUS);

        retval_cdc = cs42l83_i2c_read(codec, CS42L42_CODEC_STATUS);

        cs42l83_clear_irq_status_regs(codec, false);

        codec_dbg(codec, "cs42l83_read_status_and_clear_interrupt end\n");

        if (retval_det1 < 0)
                retval_det1 = 0;
        if (retval_det2 < 0)
                retval_det2 = 0;
        if (retval_cdc < 0)
                retval_cdc = 0;

        retval = 0;
        retval = ((retval_det1 & 0xff) << 16) | ((retval_det2 & 0xff) << 8) | (retval_cdc & 0xff);

        return retval;
}

static int cs42l83_disambiguate_ur_from_int(struct hda_codec *codec)
{
        int retval_det1;
        int retval_det2;
        int retval_cdc;
        int retval;

        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);

        codec_dbg(codec, "cs42l83_disambiguate_ur_from_int start\n");

        retval_det1 = cs42l83_i2c_read(codec, CS42L42_DET_INT1_MASK);

        retval_det2 = cs42l83_i2c_read(codec, CS42L42_DET_INT2_MASK);

        retval_cdc = cs42l83_i2c_read(codec, CS42L42_CODEC_INT_MASK);

        codec_dbg(codec, "cs42l83_disambiguate_ur_from_int end\n");

        if (retval_det1 < 0)
                retval_det1 = 0xff;
        if (retval_det2 < 0)
                retval_det2 = 0xff;
        if (retval_cdc < 0)
                retval_cdc = 0xff;

        retval = 0;
        retval = ((retval_det1 & 0xff) << 16) | ((retval_det2 & 0xff) << 8) | (retval_cdc & 0xff);
        return retval;
}

void cs42l83_set_power_state_on(struct hda_codec *codec, int instate)
{
        int retval;
        int loopcnt;

        codec_dbg(codec, "cs42l83_set_power_state_on start\n");

        if (instate)
        {
                cs42l83_i2c_update_bits(codec, CS42L42_PWR_CTL1, 0x81, 0x0);

                loopcnt = 0;
                while (loopcnt < 0x14)
                {
                        retval = cs42l83_i2c_read(codec, CS42L42_SRCPL_INT_STATUS);
                        if (retval >= 0 && (retval & 0x1) == 0x1)
                                break;
                        loopcnt++;
                        msleep(2);
                }

                cs42l83_i2c_update_bits(codec, CS42L42_PWR_CTL1, 0x04, 0x0);
        }
        else
        {
                cs42l83_i2c_update_bits(codec, CS42L42_PWR_CTL1, 0x61, 0x0);

                loopcnt = 0;
                while (loopcnt < 0x14)
                {
                        retval = cs42l83_i2c_read(codec, CS42L42_SRCPL_INT_STATUS);
                        if (retval >= 0 && (retval & 0x4) == 0x4)
                                break;
                        loopcnt++;
                        msleep(2);
                }

                cs42l83_i2c_update_bits(codec, CS42L42_PWR_CTL1, 0x08, 0x0);
        }

        codec_dbg(codec, "cs42l83_set_power_state_on end\n");
}

static void cs42l83_headset_amp_setup_TDM_sample_rate(struct hda_codec *codec)
{
        cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0380 | 0x0200, 0x0200);

        cs8409_vendor_coef_update(codec, CS8409_ASP2_CLK_CTRL3, 0x0007 | 0x0042, 0x0042);
        cs8409_vendor_coef_update(codec, CS8409_ASP2_CLK_CTRL2, 0x01ff | 0x10ff, 0x10ff);
}

static void cs42l83_headset_amp_setup_TDM_proper(struct hda_codec *codec, int full)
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

                cs42l83_headset_amp_setup_TDM_sample_rate(codec);
                cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0040, 0x0040);
        }

        tdm_in_use(codec, 1);

        cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_INTRN_STS, 0x001f);
        cs8409_vendor_coef_update(codec, CS8409_ASP_UNS_RESP_MASK, 0x800f, 0x800f);
        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6);
}

static void cs43l83_headset_amp_format_setup(struct hda_codec *codec, int set_stream_id, int full)
{
        codec_dbg(codec, "cs43l83_headset_amp_format_setup set_stream_id %d full %d\n", set_stream_id, full);

        if (set_stream_id)
        {
                cs_8409_really_update_stream_format(codec, 0x0a, 1, 2, 0);
        } else {
               snd_hda_codec_write(codec, 0x0a, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
        }

        cs42l83_headset_amp_setup_TDM_proper(codec, full);

        snd_hda_codec_write(codec, 0x2c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x000000c0);
}

static void cs_8409_headset_amp_disable_TDM_proper(struct hda_codec *codec, int full)
{
        cs8409_vendor_coef_get_locked(codec, ASP2_A_TX_CTRL1);
        cs8409_vendor_coef_set_locked(codec, ASP2_A_TX_CTRL1, 0x8800);
        cs8409_vendor_coef_get_locked(codec, ASP2_A_TX_CTRL2);
        cs8409_vendor_coef_set_locked(codec, ASP2_A_TX_CTRL2, 0x8820);

        if (full) {
                cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0xa800, 0x0000);
                cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0040, 0);
        }

        tdm_in_use(codec, 301);

        if (full) {
                cs8409_vendor_coef_set_locked(codec, CS8409_ASP_UNS_RESP_MASK, 0x0000);
                snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00000000);
        } else {
                cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_INTRN_STS, 0x001f);
                cs8409_vendor_coef_get_locked(codec, CS8409_ASP_UNS_RESP_MASK);
                cs8409_vendor_coef_set_locked(codec, CS8409_ASP_UNS_RESP_MASK, 0x800f);
                snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6);
        }
}

static void cs_8409_headset_amp_format_setup_disable(struct hda_codec *codec, int full)
{
        codec_dbg(codec, "cs_8409_headset_amp_format_setup_disable full %d\n", full);

        cs_8409_headset_amp_disable_TDM_proper(codec, full);

        snd_hda_codec_write(codec, 0x0a, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        snd_hda_codec_write(codec, 0x0a, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000);

        snd_hda_codec_write(codec, 0x2c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
}

static void cs42l83_headset_mike_format_setup_enable(struct hda_codec *codec, int nullformat, int full)
{
        if (nullformat) {
                snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_STREAM_FORMAT, 0x00004031);
                if (full)
                        snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000010);
        } else {
                if (full)
                        cs_8409_really_update_stream_format(codec, 0x1a, 1, 2, 0);
                else
                        cs_8409_really_update_stream_format(codec, 0x1a, 1, 0, 0);
        }

        cs8409_vendor_coef_set_locked(codec, ASP2_Rx_RATE1, 0xaccc);
        cs8409_vendor_coef_set_locked(codec, ASP2_Rx_NULL_INS_RMV, 0x0001);

        cs8409_vendor_coef_get_locked(codec, ASP2_A_RX_CTRL1);
        cs8409_vendor_coef_set_locked(codec, ASP2_A_RX_CTRL1, 0x0800);
        cs8409_vendor_coef_get_locked(codec, ASP2_A_RX_CTRL2);
        cs8409_vendor_coef_set_locked(codec, ASP2_A_RX_CTRL2, 0x0820);

        tdm_in_use(codec, 201);

        cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_INTRN_STS, 0x001f);
        cs8409_vendor_coef_get_locked(codec, CS8409_ASP_UNS_RESP_MASK);
        cs8409_vendor_coef_set_locked(codec, CS8409_ASP_UNS_RESP_MASK, 0x800f);
        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6);

        if (full)
                snd_hda_codec_write(codec, 0x3c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000020);
}

static void cs42l83_headset_mike_format_setup_disable(struct hda_codec *codec)
{
        cs8409_vendor_coef_get_locked(codec, ASP2_A_RX_CTRL1);
        cs8409_vendor_coef_set_locked(codec, ASP2_A_RX_CTRL1, 0x8800);
        cs8409_vendor_coef_get_locked(codec, ASP2_A_RX_CTRL2);
        cs8409_vendor_coef_set_locked(codec, ASP2_A_RX_CTRL2, 0x8820);

        tdm_in_use(codec, 202);

        cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_INTRN_STS, 0x001f);
        cs8409_vendor_coef_update(codec, CS8409_ASP_UNS_RESP_MASK, 0, 0);
        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6);

        snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000);

        snd_hda_codec_write(codec, 0x3c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
}

static void cs42l83_headset_amp_disable_and_mike_disable_TDM_proper(struct hda_codec *codec)
{
        cs8409_vendor_coef_get_locked(codec, ASP2_A_RX_CTRL1);
        cs8409_vendor_coef_set_locked(codec, ASP2_A_RX_CTRL1, 0x8800);
        cs8409_vendor_coef_get_locked(codec, ASP2_A_RX_CTRL2);
        cs8409_vendor_coef_set_locked(codec, ASP2_A_RX_CTRL2, 0x8820);

        cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL, 0xa800, 0x0000);
        cs8409_vendor_coef_update(codec, CS8409_DEV_CFG2, 0x0040, 0);

        tdm_in_use(codec, 401);

        cs8409_vendor_coef_set_locked(codec, CS8409_ASP2_INTRN_STS, 0x001f);
        cs8409_vendor_coef_update(codec, CS8409_ASP_UNS_RESP_MASK, 0, 0);
        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6);
}

static void cs42l83_headset_amp_disable_and_mike_format_setup_disable(struct hda_codec *codec)
{
        cs42l83_headset_amp_disable_and_mike_disable_TDM_proper(codec);

        snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000);

        snd_hda_codec_write(codec, 0x3c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000);
}

static void cs_8409_linein_format_setup_enable(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        const struct cs8409_apple_model *model = apple ? apple->model : NULL;

        if (!model)
                return;

        hda_set_node_power_state(codec, model->linein_amp_nid, AC_PWRST_D0);
        cs_8409_really_update_stream_format(codec, model->linein_amp_nid, 1, 1, 0);
        hda_set_node_power_state(codec, model->linein_amp_nid, AC_PWRST_D3);
        snd_hda_codec_write(codec, model->linein_amp_nid, 0, AC_VERB_SET_CONNECT_SEL, 0x00000000);
}

static void cs_8409_linein_stream_on_nid(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        const struct cs8409_apple_model *model = apple ? apple->model : NULL;

        if (!model)
                return;

        cs8409_vendor_coef_update(codec, CS8409_PAD_CFG_SLW_RATE_CTRL,
                                  model->reg82_linein_dmic_scl,
                                  model->reg82_linein_dmic_scl);
        snd_hda_codec_write(codec, model->linein_nid, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000020);
}

static void cs_8409_intmike_stream_conn_off_disable(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);

        hda_set_node_power_state(codec, apple->model->intmike_adc_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        hda_set_node_power_state(codec, apple->model->intmike_adc_nid, AC_PWRST_D3);

        cs8409_vendor_coef_update(codec, CS8409_DMIC_CFG, 0x0100, 0x0100);
}

static void cs_8409_intmike_stream_conn_off_enable(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001);

        hda_set_node_power_state(codec, apple->model->intmike_adc_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, apple->model->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);

        hda_set_node_power_state(codec, apple->model->intmike_adc_nid, AC_PWRST_D3);

        cs8409_vendor_coef_update(codec, CS8409_DMIC_CFG, 0x0100 | 0x0000, 0x0000);
}

static void cs_8409_intmike_linein_resetup(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        cs_8409_intmike_format_setup_enable(codec, 0x4033, 1);

        cs_8409_intmike_volume_setup(codec, 0x27);

        cs_8409_intmike_stream_on_nid(codec);

        cs_8409_linein_format_setup_enable(codec);

        cs_8409_linein_volume_setup(codec, 0x27);

        cs_8409_linein_stream_on_nid(codec);

        cs_8409_intmike_stream_conn_off_disable(codec);

        cs_8409_linein_stream_conn_off(codec);

        cs_8409_intmike_stream_off_nid(codec);

        cs_8409_linein_stream_off_nid(codec);

        cs_8409_really_update_stream_format(codec, apple->model->intmike_adc_nid, 1, 0, 0);

        cs_8409_linein_volume_setup(codec, 0x27);

        cs_8409_linein_format_setup_disable(codec);

        cs_8409_intmike_stream_conn_off_enable(codec);

        cs_8409_linein_stream_conn_off(codec);

        cs_8409_intmike_stream_off_nid(codec);

        cs_8409_linein_stream_off_nid(codec);

        cs_8409_intmike_volume_mute(codec);

        cs_8409_linein_volume_mute(codec);

        cs_8409_intmike_volume_unmute(codec);

        cs_8409_linein_volume_unmute(codec);

        cs_8409_inputs_power_nids_off(codec);
}

#define TIP_SENSE_PLUG 0x400000
#define TIP_SENSE_UNPLUG 0x200000
#define BUTTON_DOWN_PRESS 0x10000
#define BUTTON_UP_PRESS 0x20000
#define BUTTON_RELEASE 0x100000
#define BUTTON_TOGGLE_DOWN_PRESS 0x100
#define BUTTON_TOGGLE_UP_PRESS 0x200
#define BUTTON_DETECT_MAIN 0x1800
#define BUTTON_DETECT_MASK 0x60
#define BUTTON_DETECT1 0x40
#define BUTTON_DETECT2 0x20
#define MIKE_CONNECT 0x02
#define BUTTONS (BUTTON_UP_PRESS | BUTTON_DOWN_PRESS | BUTTON_TOGGLE_UP_PRESS | BUTTON_TOGGLE_DOWN_PRESS)
#define HSDET_AUTO_DONE 0x02
#define PDN_DONE 0x01

static void cs_8409_unplug_handle_disconnect(struct hda_codec *codec);

static void cs_8409_headset_plugin_event(struct hda_codec *codec);
static void cs_8409_headset_unplug_event(struct hda_codec *codec);
static void cs_8409_headset_type_detect_event(struct hda_codec *codec);
static int cs_8409_set_power_state(struct hda_codec *codec, int power_state);
static void cs_8409_enable_headset_streaming(struct hda_codec *codec, bool enable_output);
static void cs_8409_headset_button_detect_event(struct hda_codec *codec);
static void cs_8409_headset_button_event(struct hda_codec *codec, int buttons);
static void cs_8409_plugin_event_continued(struct hda_codec *codec);

static void cs_8409_interrupt_action(struct hda_codec *codec, int int_response)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        int update_jacks = 0;

        if (!apple)
                return;

        /*
         * Draining multiple CS42L83 status reads can coalesce a stale
         * tip-unplug bit with button-detect completion. If physical jack
         * sense confirms the plug is still inserted (register 0x77 echoed
         * in the upper byte and presence bit 0x80 set), clear the stale
         * unplug bit so button detection completes normally.
         */
        if ((int_response & TIP_SENSE_UNPLUG) &&
            (int_response & BUTTON_DETECT_MAIN) &&
            apple->jack_present == 1 && apple->have_mike) {
                int sense = cs42l83_headphone_sense(codec);

                if (sense >= 0 && (sense & 0x80)) {
                        codec_dbg(codec,
                                  "cs_8409_interrupt_action: ignoring coalesced unplug (0x%08x), jack still present (0x%04x)\n",
                                  int_response, sense);
                        int_response &= ~TIP_SENSE_UNPLUG;
                }
        }

        if ((int_response & TIP_SENSE_PLUG) == TIP_SENSE_PLUG)
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - plug in\n");
                cs_8409_headset_plugin_event(codec);
        }
        else if ((int_response & TIP_SENSE_UNPLUG) == TIP_SENSE_UNPLUG)
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - unplug\n");
                cs_8409_cs42l83_mark_jack(codec);
                cs_8409_headset_unplug_event(codec);
        }
        else if ((int_response & HSDET_AUTO_DONE) == HSDET_AUTO_DONE)
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - headset detected\n");

                cs_8409_headset_type_detect_event(codec);

                if (!(apple->have_mike)) {
                        cs_8409_cs42l83_mark_jack(codec);
                        cs_8409_plugin_event_continued(codec);
                        dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - headset detect no mike jack_report_sync\n");
                        cs_8409_cs42l83_jack_report_sync(codec);
                }
        }
        else if (int_response & BUTTON_DETECT_MAIN)
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - buttons detected\n");
                cs_8409_headset_button_detect_event(codec);

                cs_8409_cs42l83_mark_jack(codec);

                cs_8409_plugin_event_continued(codec);

                dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - button detect jack_report_sync\n");
                cs_8409_cs42l83_jack_report_sync(codec);
        }
        else if (((int_response & BUTTON_UP_PRESS) == BUTTON_UP_PRESS) ||
                 ((int_response & BUTTON_DOWN_PRESS) == BUTTON_DOWN_PRESS) ||
                 ((int_response & BUTTON_TOGGLE_UP_PRESS) == BUTTON_TOGGLE_UP_PRESS) ||
                 ((int_response & BUTTON_TOGGLE_DOWN_PRESS) == BUTTON_TOGGLE_DOWN_PRESS))
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - button event on \n");
                cs_8409_headset_button_event(codec, int_response);
                update_jacks = 1;
        }
        else if (((int_response & BUTTON_RELEASE) == BUTTON_RELEASE))
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - button event off \n");
                cs_8409_headset_button_event(codec, int_response);
                update_jacks = 1;
        }
        else if ((int_response & PDN_DONE) == PDN_DONE)
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - power down\n");
        }
        else
        {
                dev_warn(hda_codec_dev(codec), "cs_8409_interrupt_action - UNKNOWN INTERRUPT 0x%08x\n", int_response);
        }

        return;
}

static void cs42l83_headset_play_setup_on(struct hda_codec *codec);
static void cs_8409_intmike_linein_disable(struct hda_codec *codec);
static void cs_8409_headset_mike_buttons_enable(struct hda_codec *codec);

static void cs_8409_plugin_event_continued(struct hda_codec *codec)
{
        struct cs8409_spec *spec = codec->spec;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        int headset_plugged_in = 0;
        int retval = 0;

        codec_dbg(codec, "cs_8409_plugin_event_continued start\n");

        headset_plugged_in = cs_8409_set_power_state(codec, 0);

        codec_dbg(codec, "cs_8409_plugin_event_continued headset_plugged_in %d\n", headset_plugged_in);

        if (headset_plugged_in)
        {
                if (apple->playing)
                {
                        cs_8409_amps_disable_streaming(codec);

                        cs_8409_enable_headset_streaming(codec, true);
                        apple->headset_play_format_setup_needed = 0;
                }
                else
                {
                }

                codec_dbg(codec, "cs_8409_plugin_event_continued headset_phase %d\n", apple->headset_phase);

                if (apple->headset_phase >= 2)
                {
                        if (apple->capturing)
                                hda_set_node_power_state(codec, apple->model->linein_amp_nid, AC_PWRST_D3);
                        else
                                cs_8409_inputs_power_nids_off(codec);

                        retval = cs42l83_headphone_sense(codec);

                        codec_dbg(codec, "cs_8409_plugin_event_continued headphone sense 0x%x\n", retval);

                        if (retval < 0 || !(retval & 0x80))
                        {
                                dev_dbg(hda_codec_dev(codec), "cs_8409_plugin_event_continued JACK DISCONNECT UNIMPLEMENTED!!\n");
                        }

                        if (apple->have_mike)
                        {
                                if (apple->capturing && !apple->capturing_headset)
                                {
                                        codec_dbg(codec, "cs_8409_plugin_event_continued: switching active capture to headset mic\n");
                                        snd_hda_codec_cleanup_stream(codec, apple->model->intmike_adc_nid);
                                        cs_8409_capturestop_real(codec);
                                }

                                cs_8409_intmike_linein_disable(codec);

                                cs_8409_set_headset_input_src(codec, true);

                                cs_8409_headset_mike_buttons_enable(codec);

                                if (apple->capturing && !apple->capturing_headset &&
                                    spec->gen.cur_adc_stream_tag)
                                {
                                        cs_8409_store_stream_format(codec, 0x1a,
                                                                    spec->gen.cur_adc_stream_tag,
                                                                    spec->gen.cur_adc_format);
                                        if (apple->headset_play_format_setup_needed)
                                        {
                                                cs_8409_headplay_real(codec, apple->playing != 0);
                                                apple->headset_play_format_setup_needed = 0;
                                        }
                                        if (apple->headset_capture_format_setup_needed)
                                        {
                                                cs_8409_headcapture_real(codec);
                                                apple->headset_capture_format_setup_needed = 0;
                                        }
                                        snd_hda_codec_setup_stream(codec, 0x1a,
                                                                   spec->gen.cur_adc_stream_tag, 0,
                                                                   spec->gen.cur_adc_format);
                                        spec->gen.cur_adc = 0x1a;
                                        apple->capturing_headset = 1;
                                }
                        }
                }
        }
        else
               {}

        codec_dbg(codec, "cs_8409_plugin_event_continued end\n");
}

static void cs_8409_plugin_handle_detect(struct hda_codec *codec);
static void cs_8409_plugin_complete_detect(struct hda_codec *codec, int unplug);

static void cs_8409_headset_plugin_event(struct hda_codec *codec)
{
        int retval;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        codec_dbg(codec, "cs_8409_headset_plugin_event pre  plugin handle_detect\n");

        cs_8409_plugin_handle_detect(codec);

        codec_dbg(codec, "cs_8409_headset_plugin_event post plugin handle_detect\n");

        retval = read_gpio_status_check(codec);

        msleep(1800);

        codec_dbg(codec, "cs_8409_headset_plugin_event pre  plugin complete_detect\n");

        cs_8409_plugin_complete_detect(codec, 1);

        codec_dbg(codec, "cs_8409_headset_plugin_event post plugin complete_detect\n");

        if (apple->jack_present == 0) {
                codec_dbg(codec, "cs_8409_headset_plugin_event: headphone gone before detect completed, handling as unplug\n");
                cs_8409_cs42l83_mark_jack(codec);
                cs_8409_unplug_handle_disconnect(codec);
        }

        apple->headset_phase = 3;
}

static void cs_8409_plugin_handle_detect(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        WRITE_ONCE(apple->have_mike, 0);
        apple->have_buttons = 0;
        apple->headset_type = 0;

        codec_dbg(codec, "cs_8409_plugin_handle_detect start\n");

        WRITE_ONCE(apple->jack_present, 2);

        cs42l83_headset_button_detect_interrupts_off(codec);

        cs42l83_headset_set_hpout_clamp_disable(codec);

        msleep(1);

        codec_dbg(codec, "cs_8409_plugin_handle_detect end\n");
}

static void cs_8409_plugin_complete_detect(struct hda_codec *codec, int unplug)
{
        int retval;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        codec_dbg(codec, "cs_8409_plugin_complete_detect start\n");

        retval = cs42l83_headphone_sense(codec);

        codec_dbg(codec, "cs_8409_plugin_complete_detect headphone sense 0x%x\n", retval);

        if (retval >= 0 && (retval & 0x80))
        {
                codec_dbg(codec, "cs_8409_plugin_complete_detect headphone sensed\n");

                WRITE_ONCE(apple->jack_present, 1);
                apple->headset_enable = 1;

                cs42l83_complete_jack_detect(codec);

                cs42l83_power_hs_bias_on(codec);

                cs42l83_enable_hs_auto_int_on(codec);

                if (unplug)
                        cs42l83_unplug_interrupt_setup(codec);

                cs42l83_set_hpout_pulldown_off(codec);

                cs42l83_headset_detect_on(codec);
        }
        else
        {
                codec_dbg(codec, "cs_8409_plugin_complete_detect headphone NOT sensed\n");

                WRITE_ONCE(apple->jack_present, 0);
                apple->headset_enable = 0;

                dev_dbg(hda_codec_dev(codec), "cs_8409_plugin_complete_detect no headphone UNIMPLEMENTED!!\n");
        }

        codec_dbg(codec, "cs_8409_plugin_complete_detect end\n");
}

static void cs_8409_headset_type_detect_event(struct hda_codec *codec)
{
        int flag = 1;
        int headset_type = 0;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        codec_dbg(codec, "cs_8409_headset_type_detect_event start\n");

        cs42l83_enable_hs_auto_int_off(codec);

        headset_type = cs42l83_headset_type(codec);
        if (headset_type < 0) {
                codec_err(codec, "cs_8409_headset_type_detect_event: I2C read failed (%d)\n",
                          headset_type);
                return;
        }

        headset_type = headset_type & 0x3;

        codec_dbg(codec, "cs_8409_headset_type_detect_event headset type %d\n", headset_type);

        if (headset_type == 0x00 && flag == 0)
        {
        }

        if (headset_type == 0x00)
        {
                apple->headset_type = 1;
                WRITE_ONCE(apple->have_mike, 1);
                dev_dbg(hda_codec_dev(codec), "cs_8409_headset_type_detect_event headset has mike!!\n");
        }
        else if (headset_type == 0x01)
        {
                apple->headset_type = 2;
                WRITE_ONCE(apple->have_mike, 1);
                dev_dbg(hda_codec_dev(codec), "cs_8409_headset_type_detect_event headset has mike!!\n");
                }
        else if (headset_type == 0x02)
        {
                apple->headset_type = 3;
                dev_dbg(hda_codec_dev(codec), "cs_8409_headset_type_detect_event headset does not have mike!!\n");
        }
        else if (headset_type == 0x03)
        {
                apple->headset_type = 4;
                dev_dbg(hda_codec_dev(codec), "cs_8409_headset_type_detect_event headset does not have mike!!\n");
        }

        cs42l83_headset_detect_off(codec);

        cs42l83_set_hpout_pulldown_on(codec);

        msleep(1);

        cs42l83_set_hpout_clamp_enable(codec);

        msleep(1);

        if (apple->have_mike)
        {
                cs42l83_enable_hsbias_auto_clamp_on(codec);

                cs42l83_enable_hsbias_auto_clamp_off0(codec);

                cs42l83_power_hs_bias_off(codec);

                cs42l83_setup_button_detect(codec);

                cs42l83_power_hs_bias_button_on(codec);

                cs42l83_enable_hsbias_auto_clamp_off1(codec);
        }
        else
        {
                cs42l83_headset_mike_detect_off(codec);

                cs42l83_power_hs_bias_off(codec);
        }

        codec_dbg(codec, "cs_8409_headset_type_detect_event end\n");
}

static int cs_8409_set_power_state(struct hda_codec *codec, int power_state)
{
        int retval = 0;
        int retstate = 0;
        int flag = 0;

        codec_dbg(codec, "cs_8409_set_power_state start\n");

        if (flag)
        {
                retval = cs42l83_headphone_sense(codec);

                if (retval >= 0 && (retval & 0x80))
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_set_power_state JACK DETECT UNIMPLEMENTED!!\n");
                }

                retstate = 0;
        }
        else
        {
                if (power_state == 0)
                {
                        retval = cs42l83_headphone_sense(codec);

                        if (retval < 0 || !(retval & 0x80)) {
                                if (retval >= 0)
                                        dev_dbg(hda_codec_dev(codec), "cs_8409_set_power_state JACK DISCONNECT UNIMPLEMENTED!!\n");
                                retstate = 0;
                        } else {
                                retstate = 1;
                        }
                }
        }

        codec_dbg(codec, "cs_8409_set_power_state end\n");

        return retstate;
}

static void cs_8409_headset_button_detect_event(struct hda_codec *codec)
{
        int ret_button;
        int ret_mike;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        codec_dbg(codec, "cs_8409_headset_button_detect_event start\n");

        ret_button = cs42l83_handle_button_detect(codec);

        codec_dbg(codec, "cs_8409_headset_button_detect_event button data 0x%08x\n", ret_button);

        if (ret_button & BUTTON_DETECT_MASK)
        {
                codec_dbg(codec, "cs_8409_headset_button_detect_event HAVE BUTTON\n");
                apple->have_buttons = 1;
        }

        ret_mike = cs42l83_mike_connected(codec);

        codec_dbg(codec, "cs_8409_headset_button_detect_event mike data 0x%08x\n", ret_mike);

        if ((ret_mike & MIKE_CONNECT) != MIKE_CONNECT)
                dev_err(hda_codec_dev(codec), "ERROR - has mike but mike not connected - not analyzed!!\n");

        codec_dbg(codec, "cs_8409_headset_button_detect_event end\n");
}

static void cs_8409_headset_button_event(struct hda_codec *codec, int buttons)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        int btn_state = 0;

        if (!apple || !apple->have_buttons)
                return;

        codec_dbg(codec, "cs_8409_headset_button_event  buttons 0x%08x\n", buttons);

        if (buttons & BUTTON_TOGGLE_DOWN_PRESS)
                btn_state |= SND_JACK_BTN_0;
        if (buttons & BUTTON_UP_PRESS)
                btn_state |= SND_JACK_BTN_1;
        if (buttons & BUTTON_DOWN_PRESS)
                btn_state |= SND_JACK_BTN_2;

        if (btn_state) {
                apple->button_seq++;
                snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, btn_state);
                cs_8409_cs42l83_jack_report_sync(codec);
                if (buttons & (BUTTON_RELEASE | BUTTON_TOGGLE_UP_PRESS)) {
                        if (READ_ONCE(apple->mutex_owner) == current) {
                                apple->button_release_pending = true;
                        } else {
                                snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, 0);
                                snd_hda_jack_report_sync(codec);
                        }
                }
        } else if (buttons & (BUTTON_RELEASE | BUTTON_TOGGLE_UP_PRESS)) {
                snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, 0);
                cs_8409_cs42l83_jack_report_sync(codec);
        }
}

static void cs_8409_intmike_linein_disable(struct hda_codec *codec)
{
        cs_8409_intmike_stream_conn_off(codec);

        cs_8409_linein_stream_conn_off(codec);

        cs_8409_intmike_stream_off_nid(codec);

        cs_8409_linein_stream_off_nid(codec);

        cs_8409_intmike_volume_setup(codec, 0x27);

        cs_8409_intmike_format_setup_disable(codec);

        cs_8409_linein_volume_setup(codec, 0x27);

        cs_8409_linein_format_setup_disable(codec);
}

static void cs_8409_headset_mike_buttons_enable(struct hda_codec *codec)
{
        cs42l83_configure_headset_button_interrupts(codec);

        cs42l83_enable_hsbias_auto_clamp_off2(codec);

        cs42l83_hsbias_sense_on(codec);
}

static void cs_8409_headset_unplug_event(struct hda_codec *codec)
{
        int retval;

        codec_dbg(codec, "cs_8409_headset_unplug_event start\n");

        retval = cs42l83_headphone_sense(codec);

        if (retval >= 0 && (retval & 0x80))
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_headset_unplug_event headphone still sensed - NOT HANDLED - UNIMPLEMENTED!!!\n");
        }
        else if (retval >= 0)
        {
                codec_dbg(codec, "cs_8409_headset_unplug_event headphone not sensed - OK\n");

                cs_8409_unplug_handle_disconnect(codec);
        }

        codec_dbg(codec, "cs_8409_headset_unplug_event end\n");
}

static void cs_8409_unplug_handle_disconnect(struct hda_codec *codec)
{
        int retval;
        struct cs8409_spec *spec = codec->spec;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        codec_dbg(codec, "cs_8409_unplug_handle_disconnect start\n");

        cs42l83_plugin_interrupt_setup(codec);

        cs42l83_enable_hs_auto_int_off(codec);

        cs42l83_headset_detect2_off(codec);

        if (apple->have_mike)
        {
                cs42l83_power_hs_bias_off(codec);

                cs42l83_enable_hsbias_auto_clamp_off3(codec);

                cs42l83_disable_button_interrupts(codec);
        }

        retval = cs42l83_headphone_sense(codec);

        if (retval >= 0 && (retval & 0x80))
        {
                dev_warn(hda_codec_dev(codec), "cs_8409_unplug_handle_disconnect headphone still sensed, re-arming unplug IRQ\n");
                cs42l83_unplug_interrupt_setup(codec);
                return;
        }
        else if (retval >= 0)
        {
                codec_dbg(codec, "cs_8409_unplug_handle_disconnect headphone not sensed - OK\n");

                WRITE_ONCE(apple->jack_present, 0);
                apple->have_buttons = 0;
                apple->button_release_pending = false;
                snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, 0);

                dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - unplug jack_report_sync\n");
                cs_8409_cs42l83_jack_report_sync(codec);

                if (apple->playing || apple->headset_play_format_setup_needed == 0)
                {
                        codec_dbg(codec, "cs_8409_unplug_handle_disconnect playing 1 start\n");

                        cs42l83_headset_enable_off(codec);

                        cs42l83_power_off_codec_output(codec);

                        cs42l83_buffers_onoff(codec, 0);

                        if (apple->have_mike && apple->headset_mic_configured)
                                cs_8409_headset_amp_format_setup_disable(codec, 0);
                        else
                        {
                                cs42l83_power_onoff(codec, 0);

                                cs_8409_headset_amp_format_setup_disable(codec, 1);
                        }

                        cs42l83_headset_enable_off(codec);

                        cs42l83_power_off_codec_output(codec);

                        codec_dbg(codec, "cs_8409_unplug_handle_disconnect playing 1 end\n");
                }

                msleep(100);

                if (apple->playing)
                {
                        codec_dbg(codec, "cs_8409_unplug_handle_disconnect playing 2 start\n");

                        play_setup_TDM_amps12(codec, 1);

                        play_setup_amps12(codec);

                        play_setup_TDM_amps34(codec);

                        play_setup_amps34(codec);

                        play_sync_converters_on(codec);

                        codec_dbg(codec, "cs_8409_unplug_handle_disconnect playing 2 end\n");
                }

                if (!(apple->have_mike))
                {
                        if (apple->capturing)
                                hda_set_node_power_state(codec, apple->model->linein_amp_nid, AC_PWRST_D3);
                        else
                                cs_8409_inputs_power_nids_off(codec);
                }

                retval = cs42l83_headphone_sense(codec);

                if (retval >= 0 && (retval & 0x80))
                {
                        dev_err(hda_codec_dev(codec), "cs_8409_unplug_handle_disconnect headphone sensed again - NOT HANDLED - UNIMPLEMENTED!!!\n");
                }
                else if (retval >= 0)
                {
                        codec_dbg(codec, "cs_8409_unplug_handle_disconnect headset not sensed - OK\n");

                        if (apple->have_mike && apple->headset_mic_configured)
                        {
                                codec_dbg(codec, "cs_8409_unplug_handle_disconnect headset have mike start\n");

                                if (apple->capturing && apple->capturing_headset)
                                        snd_hda_codec_cleanup_stream(codec, 0x1a);

                                cs42l83_mike_disable(codec);

                                cs42l83_power_onoff(codec, 0);

                                cs42l83_headset_amp_disable_and_mike_format_setup_disable(codec);

                                cs_8409_set_headset_input_src(codec, false);

                                cs_8409_intmike_linein_resetup(codec);

                                if (apple->capturing && apple->capturing_headset &&
                                    spec->gen.cur_adc_stream_tag)
                                {
                                        codec_dbg(codec, "cs_8409_unplug_handle_disconnect: switching active capture back to internal mic\n");
                                        cs_8409_store_stream_format(codec, apple->model->intmike_adc_nid,
                                                                    spec->gen.cur_adc_stream_tag,
                                                                    spec->gen.cur_adc_format);
                                        cs_8409_capture_real(codec);
                                        snd_hda_codec_setup_stream(codec, apple->model->intmike_adc_nid,
                                                                   spec->gen.cur_adc_stream_tag, 0,
                                                                   spec->gen.cur_adc_format);
                                        spec->gen.cur_adc = apple->model->intmike_adc_nid;
                                        apple->capturing_headset = 0;
                                }

                                codec_dbg(codec, "cs_8409_unplug_handle_disconnect headset have mike end\n");
                        }

                        if (apple->capturing) {
                                hda_set_node_power_state(codec, apple->model->linein_amp_nid, AC_PWRST_D3);
                        } else {
                                if (apple->playing && !apple->have_mike)
                                        cs_8409_inputs_power_nids_off(codec);
                                if (apple->have_mike)
                                        cs_8409_inputs_power_nids_off(codec);
                        }

                        codec_dbg(codec, "cs_8409_unplug_handle_disconnect headset disable start\n");

                        cs42l83_unplug_headset_detect_off(codec);

                        codec_dbg(codec, "cs_8409_unplug_handle_disconnect headset disable 1\n");

                        cs42l83_headset_switch_control(codec);

                        codec_dbg(codec, "cs_8409_unplug_handle_disconnect headset disable end\n");
                }
        }

        codec_dbg(codec, "cs_8409_unplug_handle_disconnect headset about to reset vars\n");

        WRITE_ONCE(apple->jack_present, 0);

        apple->headset_type = 0;

        WRITE_ONCE(apple->have_mike, 0);

        apple->have_buttons = 0;

        apple->headset_play_format_setup_needed = 1;
        apple->headset_capture_format_setup_needed = 1;
        codec_dbg(codec, "cs_8409_unplug_handle_disconnect jack_present %d\n", apple->jack_present);

        codec_dbg(codec, "cs_8409_unplug_handle_disconnect end\n");
}

bool cs_8409_apple_jack_changed(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	int gpio, sense;

	if (!apple)
		return false;

	gpio = read_gpio_status_check(codec);
	if (gpio < 0)
		return false;
	if ((gpio & 0x01) == 0)
		return true;

	sense = cs42l83_headphone_sense(codec);
	if (sense >= 0 && (!!(sense & 0x80) != (apple->jack_present == 1)))
		return true;
	return false;
}

void cs_8409_apple_reconcile_jack(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	int sense;

	if (!apple)
		return;

	/* Drain and dispatch any latched CS42L83 interrupt (active-low GPIO 0x01) */
	cs_8409_external_device_unsolicited_response(codec, 0, 1);

	/* Reconcile physical headphone sense in case jack state changed without a latched IRQ */
	sense = cs42l83_headphone_sense(codec);
	if (sense < 0)
		return;

	if (apple->jack_present == 1 && !(sense & 0x80)) {
		codec_dbg(codec, "cs_8409_apple_reconcile_jack: headphone removed while suspended\n");
		cs_8409_cs42l83_mark_jack(codec);
		cs_8409_unplug_handle_disconnect(codec);
	} else if (apple->jack_present == 0 && (sense & 0x80)) {
		codec_dbg(codec, "cs_8409_apple_reconcile_jack: headphone inserted while suspended\n");
		cs_8409_headset_plugin_event(codec);
	}

	if (apple->jack_present == 1 && apple->playing &&
	    apple->headset_play_format_setup_needed == 0)
		cs_8409_apple_unmute_hp(codec);
}

static void cs42l83_headset_play_setup_on(struct hda_codec *codec)
{
        cs42l83_configure_int_mclk(codec);

        cs42l83_power_onoff(codec, 1);

        cs42l83_configure_serial_port(codec);

        cs42l83_output_set_input_sample_rate(codec);

        cs42l83_setup_audio_output(codec);

        cs42l83_buffers_onoff(codec, 1);
}

static void cs42l83_headset_disable(struct hda_codec *codec)
{
        codec_dbg(codec, "cs42l83_headset_disable start\n");

        codec_dbg(codec, "cs42l83_buffers_onoff start\n");

        cs42l83_buffers_onoff(codec, 0);

        codec_dbg(codec, "cs42l83_buffers_onoff end\n");
        codec_dbg(codec, "cs42l83_power_onoff start\n");

        cs42l83_power_onoff(codec, 0);

        codec_dbg(codec, "cs42l83_power_onoff end\n");

        codec_dbg(codec, "cs42l83_headset_disable end\n");
}

static void cs_8409_enable_headset_streaming(struct hda_codec *codec, bool enable_output)
{
        codec_dbg(codec, "cs_8409_enable_headset_streaming start\n");

        read_gpio_status_check(codec);

        cs43l83_headset_amp_format_setup(codec, 1, 1);

        cs42l83_headset_play_setup_on(codec);

        if (enable_output) {
                cs42l83_set_power_state_on(codec, 0);

                cs42l83_headset_enable_on(codec);
        }

        codec_dbg(codec, "cs_8409_enable_headset_streaming end\n");
}

static void cs_8409_disable_headset_streaming(struct hda_codec *codec)
{
        codec_dbg(codec, "cs_8409_disable_headset_streaming start\n");

        cs42l83_headset_enable_off(codec);

        codec_dbg(codec, "cs_8409_disable_headset_streaming cs42l83_power_off_codec_output start\n");

        cs42l83_power_off_codec_output(codec);

        codec_dbg(codec, "cs_8409_disable_headset_streaming cs42l83_power_off_codec_output end\n");

        cs42l83_headset_disable(codec);

        cs_8409_headset_amp_format_setup_disable(codec, 1);

        cs42l83_headset_enable_off(codec);

        codec_dbg(codec, "cs_8409_disable_headset_streaming 1 cs42l83_power_off_codec_output start\n");

        cs42l83_power_off_codec_output(codec);

        codec_dbg(codec, "cs_8409_disable_headset_streaming 1 cs42l83_power_off_codec_output end\n");

        codec_dbg(codec, "cs_8409_disable_headset_streaming end\n");
}

static void cs_8409_headplay_real(struct hda_codec *codec, bool enable_output)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        codec_dbg(codec, "cs_8409_headplay_real start\n");

        if (apple->headset_enable == 0)
        {
                codec_dbg(codec, "cs_8409_headplay_real enable 0\n");
        }
        else if (apple->headset_enable == 1)
        {
                codec_dbg(codec, "cs_8409_headplay_real enable 1\n");
                cs_8409_enable_headset_streaming(codec, enable_output);
        }
        else if (apple->headset_enable == 2)
        {
                codec_dbg(codec, "cs_8409_headplay_real enable 2\n");
        }

        codec_dbg(codec, "cs_8409_headplay_real end\n");
}

static void cs_8409_headplaystop_real(struct hda_codec *codec)
{
        codec_dbg(codec, "cs_8409_headplaystop_real start\n");

        cs_8409_disable_headset_streaming(codec);

        codec_dbg(codec, "cs_8409_headplaystop_real end\n");
}

static void cs_8409_enable_headset_mike_streaming(struct hda_codec *codec)
{
        codec_dbg(codec, "cs_8409_enable_headset_mike_streaming start\n");

        read_gpio_status_check(codec);

        cs42l83_headset_mike_format_setup_enable(codec, 0, 1);

        cs42l83_input_set_output_sample_rate(codec);

        cs42l83_mike_setup_audio_input(codec);

        cs42l83_mike_enable(codec);

        cs42l83_set_power_state_on(codec, 1);

        cs42l83_headset_mike_adc_unmutevol(codec, 1);

        codec_dbg(codec, "cs_8409_enable_headset_mike_streaming end\n");
}

static void cs_8409_disable_headset_mike_streaming(struct hda_codec *codec)
{
        codec_dbg(codec, "cs_8409_disable_headset_mike_streaming start\n");

        cs42l83_headset_mike_adc_unmutevol(codec, 0);

        cs42l83_power_off_codec_input(codec);

        cs42l83_mike_disable(codec);

        cs42l83_headset_mike_format_setup_disable(codec);

        cs42l83_headset_mike_adc_unmutevol(codec, 0);
        cs42l83_power_off_codec_input(codec);

        codec_dbg(codec, "cs_8409_disable_headset_mike_streaming end\n");
}

static void cs_8409_headcapture_real(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        codec_dbg(codec, "cs_8409_headcapture_real start\n");

        if (apple->headset_enable == 0)
        {
                codec_dbg(codec, "cs_8409_headcapture_real enable 0\n");
        }
        else if (apple->headset_enable == 1)
        {
                codec_dbg(codec, "cs_8409_headcapture_real enable 1\n");
                cs_8409_enable_headset_mike_streaming(codec);
        }
        else if (apple->headset_enable == 2)
        {
                codec_dbg(codec, "cs_8409_headcapture_real enable 2\n");
        }

        codec_dbg(codec, "cs_8409_headcapture_real end\n");
}

static void cs_8409_headcapturestop_real(struct hda_codec *codec)
{
        codec_dbg(codec, "cs_8409_headcapturestop_real start\n");

        cs_8409_disable_headset_mike_streaming(codec);

        codec_dbg(codec, "cs_8409_headcapturestop_real end\n");
}

int cs_8409_boot_setup(struct hda_codec *codec)
{
	struct cs8409_spec *spec = codec->spec;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!spec || !apple || !apple->model) {
		codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",
			   codec->core.subsystem_id);
		return -ENODEV;
	}

	cancel_delayed_work_sync(&spec->i2c_clk_work);
	mutex_lock(&spec->i2c_mux);
	spec->i2c_clck_enabled = 0;
	mutex_unlock(&spec->i2c_mux);

	return cs_8409_real_config(codec);
}

static void cs_8409_play_setup(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (apple && apple->model)
		cs_8409_play_real(codec);
	else
		codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",
			   codec->core.subsystem_id);
}

static void cs_8409_play_cleanup(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (apple && apple->model)
		cs_8409_playstop_real(codec);
	else
		codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",
			   codec->core.subsystem_id);
}

static void cs_8409_capture_setup(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (apple && apple->model)
		cs_8409_capture_real(codec);
	else
		codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",
			   codec->core.subsystem_id);
}

static void cs_8409_capture_cleanup(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (apple && apple->model)
		cs_8409_capturestop_real(codec);
	else
		codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",
			   codec->core.subsystem_id);
}

static void cs_8409_cs42l83_unsolicited_response_finalize(struct hda_codec *codec, unsigned int res);

static void cs_8409_perform_external_device_unsolicited_responses(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	struct unsol_item *unsol_entry;

	while (apple && !list_empty(&apple->unsol_list)) {
		unsigned int res;

		unsol_entry = list_first_entry(&apple->unsol_list, struct unsol_item, list);
		list_del_init(&unsol_entry->list);
		res = unsol_entry->res;
		if (unsol_entry->idx < ARRAY_SIZE(apple->unsol_items_prealloc_used))
			apple->unsol_items_prealloc_used[unsol_entry->idx] = 0;
		memset(unsol_entry, 0, sizeof(*unsol_entry));
		cs_8409_cs42l83_unsolicited_response_finalize(codec, res);
	}
}

void cs_8409_cs42l83_unsolicited_response(struct hda_codec *codec, unsigned int res)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return;

	if (apple->block_unsol) {
		int itm;
		int new_itm = -1;

		for (itm = 0; itm < ARRAY_SIZE(apple->unsol_items_prealloc_used); itm++) {
			if (apple->unsol_items_prealloc_used[itm] == 0) {
				new_itm = itm;
				break;
			}
		}
		if (new_itm < 0) {
			codec_dbg(codec, "cs_8409_cs42l83_unsolicited_response - IGNORING UNSOL RESPONSE\n");
			return;
		}
		apple->unsol_items_prealloc_used[new_itm] = 1;
		memset(&apple->unsol_items_prealloc[new_itm], 0, sizeof(struct unsol_item));
		apple->unsol_items_prealloc[new_itm].res = res;
		apple->unsol_items_prealloc[new_itm].idx = new_itm;
		list_add_tail(&apple->unsol_items_prealloc[new_itm].list, &apple->unsol_list);
		return;
	}

	apple->block_unsol = 1;
	cs_8409_cs42l83_unsolicited_response_finalize(codec, res);
	if (!list_empty(&apple->unsol_list))
		cs_8409_perform_external_device_unsolicited_responses(codec);
	apple->block_unsol = 0;
}

static void cs_8409_cs42l83_unsolicited_response_finalize(struct hda_codec *codec, unsigned int res)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || apple->headset_phase == 0)
		return;

	cs_8409_external_device_unsolicited_response(codec, 0, 1);
}

static void cs_8409_headplay_setup(struct hda_codec *codec, bool enable_output)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (apple && apple->model)
		cs_8409_headplay_real(codec, enable_output);
	else
		codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",
			   codec->core.subsystem_id);
}

static void cs_8409_headplay_cleanup(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (apple && apple->model)
		cs_8409_headplaystop_real(codec);
	else
		codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",
			   codec->core.subsystem_id);
}

static void cs_8409_headcapture_setup(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (apple && apple->model)
		cs_8409_headcapture_real(codec);
	else
		codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",
			   codec->core.subsystem_id);
}

static void cs_8409_headcapture_cleanup(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (apple && apple->model)
		cs_8409_headcapturestop_real(codec);
	else
		codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",
			   codec->core.subsystem_id);
}

void cs_8409_pcm_playback_pre_prepare_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec,
                               unsigned int stream_tag, unsigned int format, struct snd_pcm_substream *substream,
                               int action)
{
	struct cs8409_apple_state *apple;

	if (WARN_ON_ONCE(!codec))
		return;
	apple = cs8409_apple_state(codec);
	if (!apple)
		return;

	if (action == HDA_GEN_PCM_ACT_PREPARE) {
		apple->play_init_count++;

		cs_8409_store_stream_format(codec, 0x02, stream_tag, format);
		cs_8409_store_stream_format(codec, 0x03, stream_tag, format);
		cs_8409_store_stream_format(codec, 0x0a, stream_tag, format);

		apple->stream_channels = (substream && substream->runtime) ?
					 substream->runtime->channels : 2;

		if (apple->play_init_count == 1) {
			if (apple->jack_present) {
				apple->block_unsol = 1;
				if (apple->have_mike) {
					if (apple->headset_play_format_setup_needed) {
						cs_8409_headplay_setup(codec, true);
						apple->headset_play_format_setup_needed = 0;
					} else {
						cs_8409_really_update_stream_format(codec, 0x0a, 1, 2, 0);
						cs_8409_apple_unmute_hp(codec);
					}
				} else {
					cs_8409_headplay_setup(codec, true);
					apple->headset_play_format_setup_needed = 0;
				}
			} else {
				cs_8409_play_setup(codec);
			}
			apple->playing = 0;
		} else {
			/*
			 * Keep HDA converter stream tag/format/channel mapping synced
			 * across repeated prepare calls (e.g. XRUN recovery) without
			 * re-running heavy I2C amp initialization.
			 */
			if (apple->jack_present) {
				cs_8409_really_update_stream_format(codec, 0x0a, 1, 2, 0);
			} else {
				cs_8409_really_update_stream_format(codec, 0x02, 1, 2, 0);
				cs_8409_really_update_stream_format(codec, 0x03, 1, 2,
								    (apple->stream_channels == 2) ? 0 : 2);
			}
		}
	}
}

void cs_8409_playback_pcm_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec,
			       struct snd_pcm_substream *substream, int action)
{
	struct cs8409_apple_state *apple;

	if (WARN_ON_ONCE(!codec))
		return;
	apple = cs8409_apple_state(codec);
	if (!apple)
		return;

	if (action == HDA_GEN_PCM_ACT_OPEN) {
		apple->play_init_count = 0;
	} else if (action == HDA_GEN_PCM_ACT_PREPARE) {
		apple->block_unsol = 0;
		if (!list_empty(&apple->unsol_list))
			cs_8409_perform_external_device_unsolicited_responses(codec);
		apple->playing = 1;
	} else if (action == HDA_GEN_PCM_ACT_CLEANUP) {
		apple->playing = 0;
		apple->play_init_count = 0;
		if (apple->jack_present) {
			apple->block_unsol = 1;
			if (!(apple->capturing && apple->capturing_headset)) {
				cs_8409_headplay_cleanup(codec);
				apple->headset_play_format_setup_needed = 1;
			} else {
				cs_8409_apple_mute_hp(codec);
			}
		} else {
			cs_8409_play_cleanup(codec);
		}
		apple->block_unsol = 0;
		if (!list_empty(&apple->unsol_list))
			cs_8409_perform_external_device_unsolicited_responses(codec);
	}
}

void cs_8409_pcm_capture_pre_prepare_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec,
                               unsigned int stream_tag, unsigned int format, struct snd_pcm_substream *substream,
                               int action)
{
	struct cs8409_apple_state *apple;

	if (WARN_ON_ONCE(!codec))
		return;
	apple = cs8409_apple_state(codec);
	if (!apple)
		return;

	if (action == HDA_GEN_PCM_ACT_PREPARE) {
		hda_nid_t nid = cs_8409_get_active_capture_nid(codec, hinfo);

		apple->capture_init_count++;
		cs_8409_store_stream_format(codec, nid, stream_tag, format);

		if (apple->capture_init_count == 1) {
			if (apple->jack_present && apple->have_mike) {
				apple->block_unsol = 1;
				apple->capturing_headset = 1;
				if (apple->headset_play_format_setup_needed) {
					cs_8409_headplay_setup(codec, apple->playing != 0);
					apple->headset_play_format_setup_needed = 0;
				}
				if (apple->headset_capture_format_setup_needed) {
					cs_8409_headcapture_setup(codec);
					apple->headset_capture_format_setup_needed = 0;
				}
			} else {
				apple->capturing_headset = 0;
				cs_8409_capture_setup(codec);
			}
			apple->capturing = 0;
		}
	}
}

void cs_8409_capture_pcm_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec,
			      struct snd_pcm_substream *substream, int action)
{
	struct cs8409_apple_state *apple;

	if (WARN_ON_ONCE(!codec))
		return;
	apple = cs8409_apple_state(codec);
	if (!apple)
		return;

	if (action == HDA_GEN_PCM_ACT_OPEN) {
		apple->capture_init_count = 0;
	} else if (action == HDA_GEN_PCM_ACT_PREPARE) {
		apple->block_unsol = 0;
		if (!list_empty(&apple->unsol_list))
			cs_8409_perform_external_device_unsolicited_responses(codec);
		apple->capturing = 1;
	} else if (action == HDA_GEN_PCM_ACT_CLEANUP) {
		apple->capturing = 0;
		apple->capture_init_count = 0;
		if (apple->capturing_headset) {
			apple->block_unsol = 1;
			if (apple->headset_capture_format_setup_needed == 0) {
				cs_8409_headcapture_cleanup(codec);
				apple->headset_capture_format_setup_needed = 1;
			}
			if (!apple->playing && apple->headset_play_format_setup_needed == 0) {
				cs_8409_headplay_cleanup(codec);
				apple->headset_play_format_setup_needed = 1;
			}
			apple->capturing_headset = 0;
		} else {
			cs_8409_capture_cleanup(codec);
		}
		apple->block_unsol = 0;
		if (!list_empty(&apple->unsol_list))
			cs_8409_perform_external_device_unsolicited_responses(codec);
	}
}

static int cs_8409_real_config(struct hda_codec *codec)
{
	int err;

	err = cs_8409_boot_setup_real(codec);
	if (err < 0)
		return err;

	snd_hda_sync_power_state(codec, 0x48, AC_PWRST_D0);
	snd_hda_sync_power_state(codec, 0x49, AC_PWRST_D0);
	snd_hda_sync_power_state(codec, 0x4a, AC_PWRST_D0);
	snd_hda_sync_power_state(codec, 0x4b, AC_PWRST_D0);

	return 0;
}
