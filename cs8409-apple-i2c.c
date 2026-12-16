// SPDX-License-Identifier: GPL-2.0-or-later
/* Apple CS8409 vendor coefficient & I2C engine + CS42L83 I2C ops */

#include "cs8409-apple.h"

static unsigned int hda_set_node_power_state_dbg(struct hda_codec *codec, hda_nid_t nid, unsigned int power_state, bool dbgflg)
{
        unsigned int wcaps = get_wcaps(codec, nid);
        unsigned int state = power_state;
	if (dbgflg) codec_dbg(codec, "hda_set_node_power_state  nid 0x%02x power %d\n",nid,power_state);
        state = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_POWER_STATE, 0);
        if (!(state & AC_PWRST_ERROR)) {
	        if (((state >> 4) & 0x0f) != power_state ||
		    (state & 0x0f) != power_state) {
        	        if (nid == 0x01 || (wcaps & AC_WCAP_POWER)) {
                	        if (nid != 0x01 && codec->power_filter) {
                        	        state = codec->power_filter(codec, nid, power_state);
                        	        if (state != power_state && power_state == AC_PWRST_D3)
						{}
                        	        else
                                	        snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_POWER_STATE, power_state);
                	        }
                	        else
                        	        snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_POWER_STATE, power_state);

	        	        state = snd_hda_sync_power_state(codec, nid, power_state);
		        }
			else
				dev_info(hda_codec_dev(codec), "hda_set_node_power_state no power cap!!\n");
		}
	}
	else {
		dev_info(hda_codec_dev(codec), "hda_set_node_power_state ERROR!! nid 0x%02x 0x%04x\n",nid, state);
	}
	if (dbgflg) codec_dbg(codec, "hda_set_node_power_state end power %d\n",state);

        return state;
}

unsigned int hda_set_node_power_state(struct hda_codec *codec, hda_nid_t nid, unsigned int power_state)
{
        return hda_set_node_power_state_dbg(codec, nid, power_state, 0);
}

void snd_hda_double_reset(struct hda_codec *codec)
{
	codec_dbg(codec, "snd_hda_double_reset\n");
	snd_hda_codec_write(codec, codec->core.afg, 0, 0xfff, 0);
	msleep(1);
}

void cs42l83_headset_button_detect_interrupts_off(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_headset_button_detect_interrupts_off\n");

        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);

        cs42l83_i2c_read(codec, CS42L83_DET_INT2_STATUS);

        cs42l83_i2c_read(codec, CS42L42_DET_INT2_MASK);
        cs42l83_i2c_write(codec, CS42L42_DET_INT2_MASK, 0x00ff);

        cs42l83_i2c_write(codec, CS42L42_DET_INT2_MASK, 0x00ff);
}

void cs42l83_headset_set_hpout_clamp_disable(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_headset_set_hpout_clamp_disable\n");

        cs42l83_i2c_read(codec, CS42L42_DAC_CTL2);
        cs42l83_i2c_write(codec, CS42L42_DAC_CTL2, 0x0006);
}

void cs42l83_complete_jack_detect(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_complete_jack_detect\n");

        cs42l83_i2c_read(codec, CS42L42_MIC_DET_CTL1);
        cs42l83_i2c_write(codec, CS42L42_MIC_DET_CTL1, 0x00b5);

        cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);
        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x0001);
}

void cs42l83_power_hs_bias_on(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_power_hs_bias_on\n");

        cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL2);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL2, 0x0008);

        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x0007);
        msleep(20);

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL2);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL2, 0x0000);
}

void cs42l83_enable_hs_auto_int_on(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_enable_hs_auto_int_on\n");

        cs42l83_i2c_read(codec, CS42L42_CODEC_INT_MASK);
        cs42l83_i2c_write(codec, CS42L42_CODEC_INT_MASK, 0x0001);
}

void cs42l83_unplug_interrupt_setup(struct hda_codec *codec)
{
        int retval;
        int newval;

	codec_dbg(codec, "cs42l83_unplug_interrupt_setup\n");

        cs42l83_i2c_read(codec, CS42L83_DET_INT1_STATUS);

        retval = cs42l83_i2c_read(codec, CS42L42_DET_INT1_MASK);

        newval = (retval & 0x9f) | 0x40;

        cs42l83_i2c_write(codec, CS42L42_DET_INT1_MASK, 0x00c0);
}

void cs42l83_set_hpout_pulldown_off(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_set_hpout_pulldown_off\n");

        cs42l83_i2c_update_bits(codec, CS42L42_DAC_CTL2, 0xf0, 0x80);
}

void cs42l83_headset_detect_on(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_headset_detect_on\n");

        /* Allow HSBIAS to finish settling before starting auto headset detect */
        usleep_range(20000, 25000);

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL1);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL1, 0x0072);

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL2);

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL2);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL2, 0x00c2);
}

void cs42l83_headset_detect_off(struct hda_codec *codec)
{
        int retval;

	codec_dbg(codec, "cs42l83_headset_detect_off\n");

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL1);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL1, 0x0072);

        retval = cs42l83_i2c_read(codec, CS42L42_HSDET_CTL2);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL2, 0x0082);
}

void cs42l83_enable_hs_auto_int_off(struct hda_codec *codec)
{
        int retval;
        int newval;

	codec_dbg(codec, "cs42l83_enable_hs_auto_int_off\n");

        retval = cs42l83_i2c_read(codec, CS42L42_CODEC_INT_MASK);

        newval = (retval & 0xfd) | 0x02;

        cs42l83_i2c_write(codec, CS42L42_CODEC_INT_MASK, 0x0003);
}

int cs42l83_headset_type(struct hda_codec *codec)
{
        int retval_type;

	codec_dbg(codec, "cs42l83_headset_type\n");

        retval_type = cs42l83_i2c_read(codec, CS42L42_HS_DET_STATUS);

        return retval_type;
}

void cs42l83_set_hpout_pulldown_on(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_set_hpout_pulldown_on\n");

        cs42l83_i2c_read(codec, CS42L42_DAC_CTL2);
        cs42l83_i2c_write(codec, CS42L42_DAC_CTL2, 0x0006);
}

void cs42l83_set_hpout_clamp_enable(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_set_hpout_clamp_enable\n");

        cs42l83_i2c_update_bits(codec, CS42L42_DAC_CTL2, 0x04, 0x00);
}

void cs42l83_headset_mike_detect_off(struct hda_codec *codec)
{
        int retval;
        int newval;

	codec_dbg(codec, "cs42l83_headset_mike_detect_off\n");

        retval = cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);

        newval = (retval & 0xe7);

        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x0007);
}

void cs42l83_power_hs_bias_off(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_power_hs_bias_off\n");

        cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL2);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL2, 0x008a);

        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x0003);

        msleep(0x28);

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL2);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL2, 0x0082);

        msleep(0x14);
}

void cs42l83_enable_hsbias_auto_clamp_on(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_enable_hsbias_auto_clamp_on\n");

        cs42l83_i2c_read(codec, CS42L42_HSBIAS_SC_AUTOCTL);
        cs42l83_i2c_write(codec, CS42L42_HSBIAS_SC_AUTOCTL, 0x0003);
}

void cs42l83_enable_hsbias_auto_clamp_off0(struct hda_codec *codec)
{
        codec_dbg(codec, "cs42l83_enable_hsbias_auto_clamp_off0\n");

        cs42l83_i2c_read(codec, CS42L42_HSBIAS_SC_AUTOCTL);
        cs42l83_i2c_write(codec, CS42L42_HSBIAS_SC_AUTOCTL, 0x0003);

        cs42l83_i2c_write(codec, CS42L42_HSBIAS_SC_AUTOCTL, 0x0046);
}

void cs42l83_setup_button_detect(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_setup_button_detect\n");

        cs42l83_i2c_read(codec, CS42L83_DET_INT2_STATUS);

        cs42l83_i2c_read(codec, CS42L42_DET_INT2_MASK);
        cs42l83_i2c_write(codec, CS42L42_DET_INT2_MASK, 0x00e7);

        cs42l83_i2c_read(codec, CS42L42_MIC_DET_CTL2);
        cs42l83_i2c_write(codec, CS42L42_MIC_DET_CTL2, 0x003f);

        cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);
        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x0003);

        cs42l83_i2c_read(codec, CS42L42_DET_STATUS2);

        cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);
        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x001b);

        cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);
        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x009b);
}

void cs42l83_power_hs_bias_button_on(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_power_hs_bias_button_on\n");

        cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL2);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL2, 0x008a);

        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x009f);

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL2);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL2, 0x0082);
}

void cs42l83_enable_hsbias_auto_clamp_off1(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_enable_hsbias_auto_clamp_off1\n");

        cs42l83_i2c_read(codec, CS42L42_HSBIAS_SC_AUTOCTL);
        cs42l83_i2c_write(codec, CS42L42_HSBIAS_SC_AUTOCTL, 0x0006);

        cs42l83_i2c_write(codec, CS42L42_HSBIAS_SC_AUTOCTL, 0x0046);
}

int cs42l83_handle_button_detect(struct hda_codec *codec)
{
        int ret_ignore;
        int ret_mask;
        int ret_sense;
        int ret_state1 = 0;
        int ret_state2 = 0;

	codec_dbg(codec, "cs42l83_handle_button_detect\n");

        ret_mask = cs42l83_i2c_read(codec, CS42L42_DET_INT2_MASK);

        if (ret_mask < 0 || (~ret_mask & 0x18) != 0x18)
        {
                codec_warn(codec, "cs42l83_handle_button_detect invalid mask 0x%08x\n", ret_mask);
                return 0;
        }

        ret_ignore = cs42l83_i2c_read(codec, CS42L83_DET_INT2_STATUS);

        cs42l83_i2c_read(codec, CS42L42_DET_INT2_MASK);
        cs42l83_i2c_write(codec, CS42L42_DET_INT2_MASK, 0x00ff);

        ret_sense = cs42l83_i2c_read(codec, CS42L42_DET_STATUS1);

        ret_state1 = cs42l83_i2c_read(codec, CS42L42_DET_STATUS2);
        ret_state2 = cs42l83_i2c_read(codec, CS42L42_DET_STATUS2);

        cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);
        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x001f);

        if (ret_sense < 0 || ret_state1 < 0 || ret_state2 < 0)
                return 0;

        return ((ret_sense & 0xff) << 16) | ((ret_state2 & 0xff) << 8) | (ret_state1 & 0xff);
}

int cs42l83_mike_connected(struct hda_codec *codec)
{
	int ret_connect = 0;
	int retval = 0;

	codec_dbg(codec, "cs42l83_mike_connected\n");

        cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);
        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x001e);

        cs42l83_i2c_read(codec, CS42L42_MIC_DET_CTL1);
        cs42l83_i2c_write(codec, CS42L42_MIC_DET_CTL1, 0x00b5);

        ret_connect = cs42l83_i2c_read(codec, CS42L42_DET_STATUS2);

        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x001f);

        if (ret_connect < 0)
                return 0;

        retval = ((ret_connect > 1) & 0x01);

        return ret_connect;
}

static const struct cs8409_i2c_param cs42l83_mclk_pll_seq[] = {
        { CS42L42_MCLK_CTL, 0x0002 },
        { CS42L42_PLL_DIV_CFG1, 0x0002 },
        { CS42L42_PLL_DIV_FRAC0, 0x00ff },
        { CS42L42_PLL_DIV_FRAC1, 0x009c },
        { CS42L42_PLL_DIV_FRAC2, 0x0070 },
        { CS42L42_PLL_DIV_INT, 0x002e },
        { CS42L42_PLL_CTL4, 0x0003 },
        { CS42L42_PLL_CAL_RATIO, 0x005d },
        { CS42L42_PLL_CTL3, 0x0010 },
        { CS42L42_PLL_CTL1, 0x0001 },
        { CS42L42_FSYNC_P_LOWER, 0x00ff },
        { CS42L42_FSYNC_P_UPPER, 0x0000 },
};

void cs42l83_configure_int_mclk(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_configure_int_mclk\n");

        cs42l83_i2c_read(codec, CS42L42_SRC_CTL);
        cs42l83_i2c_write(codec, CS42L42_SRC_CTL, 0x0010);

        cs42l83_i2c_bulk_write(codec, cs42l83_mclk_pll_seq, ARRAY_SIZE(cs42l83_mclk_pll_seq));

        cs42l83_i2c_read(codec, CS42L42_MCLK_SRC_SEL);
        cs42l83_i2c_write(codec, CS42L42_MCLK_SRC_SEL, 0x0000);

        cs42l83_i2c_write(codec, CS42L42_ASP_FRM_CFG, 0x0000);
}

void cs42l83_power_onoff(struct hda_codec *codec, bool onflag)
{
	codec_dbg(codec, "cs42l83_power_onoff\n");

        if (onflag)
        {
                cs42l83_i2c_read(codec, CS42L42_ASP_CLK_CFG);
                cs42l83_i2c_write(codec, CS42L42_ASP_CLK_CFG, 0x0020);

                cs42l83_i2c_write(codec, CS42L42_PLL_CTL1, 0x0001);
                cs42l83_i2c_write(codec, CS42L42_OSC_SWITCH, 0x0001);
        }
        else
        {
                cs42l83_i2c_write(codec, CS42L42_OSC_SWITCH, 0x0000);
                cs42l83_i2c_write(codec, CS42L42_PLL_CTL1, 0x0000);
        }
}

void cs42l83_configure_serial_port(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_configure_serial_port\n");

        cs42l83_i2c_read(codec, CS42L42_SP_TX_ISOC_CTL);
        cs42l83_i2c_write(codec, CS42L42_SP_TX_ISOC_CTL, 0x0005);

        cs42l83_i2c_read(codec, CS42L42_SP_RX_ISOC_CTL);
        cs42l83_i2c_write(codec, CS42L42_SP_RX_ISOC_CTL, 0x0005);

        cs42l83_i2c_read(codec, CS42L42_SP_RX_FS);
        cs42l83_i2c_write(codec, CS42L42_SP_RX_FS, 0x008a);

        cs42l83_i2c_read(codec, CS42L42_SP_TX_FS);
        cs42l83_i2c_write(codec, CS42L42_SP_TX_FS, 0x00ca);

        cs42l83_i2c_read(codec, CS42L42_ASP_FRM_CFG);
        cs42l83_i2c_write(codec, CS42L42_ASP_FRM_CFG, 0x0002);
}

void cs42l83_output_set_input_sample_rate(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_output_set_input_sample_rate\n");

        cs42l83_i2c_read(codec, CS42L42_SRC_SDIN_FS);
        cs42l83_i2c_write(codec, CS42L42_SRC_SDIN_FS, 0x004a);

        cs42l83_i2c_read(codec, CS42L42_SP_RX_FS);
        cs42l83_i2c_write(codec, CS42L42_SP_RX_FS, 0x008a);

        cs42l83_i2c_read(codec, CS42L42_IN_ASRC_CLK);
        cs42l83_i2c_write(codec, CS42L42_IN_ASRC_CLK, 0x0000);

        cs42l83_i2c_update_bits(codec, CS42L42_FS_RATE_EN, 0x01, 0x01);
}

void cs42l83_setup_audio_output(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_setup_audio_output\n");

        cs42l83_i2c_write(codec, CS42L42_DAC_CTL2, 0x0002);

        cs42l83_i2c_read(codec, CS42L42_HP_CTL);
        cs42l83_i2c_write(codec, CS42L42_HP_CTL, 0x000d);

        {
                struct cs8409_apple_state *apple = cs8409_apple_state(codec);
                unsigned int vol_l, vol_r;

                if (!apple)
                        return;
                vol_l = (apple->hp_mute[0] || apple->hp_vol[0] == 0) ?
                        0x3f : (63 - apple->hp_vol[0]);
                vol_r = (apple->hp_mute[1] || apple->hp_vol[1] == 0) ?
                        0x3f : (63 - apple->hp_vol[1]);

                cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_CH1_BIT_LSB, 0x0000);
                cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_CH2_BIT_LSB, 0x0020);
                cs42l83_i2c_write(codec, CS42L42_MIXER_CHA_VOL, vol_l);
                cs42l83_i2c_write(codec, CS42L42_MIXER_CHB_VOL, vol_r);
        }
        cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_CH1_AP_RES, 0x0002);
        cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_CH2_AP_RES, 0x0002);

        cs42l83_i2c_read(codec, CS42L42_SLOW_START_ENABLE);
        cs42l83_i2c_write(codec, CS42L42_SLOW_START_ENABLE, 0x0000);
}

void cs42l83_buffers_onoff(struct hda_codec *codec, bool onflag)
{
	codec_dbg(codec, "cs42l83_buffers_onoff\n");

        if (onflag)
        {
                cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_EN, 0x000c);
        }
        else
        {
                cs42l83_i2c_write(codec, CS42L42_ASP_RX_DAI0_EN, 0x0000);
        }
}

static const struct cs8409_i2c_param cs42l83_hp_enable_seq[] = {
        { CS42L83_TEST_KEY, 0x0099 },
        { CS42L83_HS_CTL_UNDOC, 0x0030 },
        { CS42L83_CLASSH_CTL, 0x0000 },
        { CS42L83_TEST_KEY, 0x0000 },
};

void cs42l83_headset_enable_on(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_headset_enable_on\n");

	if (cs42l83_i2c_bulk_write(codec, cs42l83_hp_enable_seq,
				   ARRAY_SIZE(cs42l83_hp_enable_seq)) < 0) {
		cs42l83_i2c_write(codec, CS42L83_TEST_KEY, 0x0000);
		return;
	}

	cs42l83_i2c_update_bits(codec, CS42L42_HP_CTL, 0x0c, 0x00);
}

void cs42l83_plugin_interrupt_setup(struct hda_codec *codec)
{
        int retval;
        int newval;

	codec_dbg(codec, "cs42l83_plugin_interrupt_setup\n");

        codec_dbg(codec, "command cs42l83_plugin_interrupt_setup start\n");

        cs42l83_i2c_read(codec, CS42L83_DET_INT1_STATUS);

        retval = cs42l83_i2c_read(codec, CS42L42_DET_INT1_MASK);

        newval = (retval & 0x9f) | 0x20;

        codec_dbg(codec, "cs42l83_plugin_interrupt_setup 0x%04x 0x%04x: 0x%04x (0x%04x 0x%04x 0x%04x)\n",0x90,0x1b79,newval,0x00a0,retval,0x00c0);

        cs42l83_i2c_write(codec, CS42L42_DET_INT1_MASK, 0x00a0);

        codec_dbg(codec, "command cs42l83_plugin_interrupt_setup end\n");
}

void cs42l83_headset_detect2_off(struct hda_codec *codec)
{
        int retval;
        int newval;

	codec_dbg(codec, "cs42l83_headset_detect2_off\n");

        cs42l83_i2c_read(codec, CS42L83_DET_INT2_STATUS);

        retval = cs42l83_i2c_read(codec, CS42L42_DET_INT2_MASK);

        newval = (retval | 0x38);

        codec_dbg(codec, "cs42l83_headset_detect2_off 0x%04x 0x%04x: 0x%04x (0x%04x 0x%04x 0x%04x)\n",0x90,0x1b7a,newval,0x00ff,retval,0x00ff);

        cs42l83_i2c_write(codec, CS42L42_DET_INT2_MASK, 0x00ff);

        retval = cs42l83_i2c_read(codec, CS42L42_MISC_DET_CTL);

        newval = (retval & 0xe7);

        codec_dbg(codec, "cs42l83_headset_detect2_off 0x%04x 0x%04x: 0x%04x (0x%04x 0x%04x 0x%04x)\n",0x90,0x1b7c,newval,0x00a0,retval,0x00c0);

        cs42l83_i2c_write(codec, CS42L42_MISC_DET_CTL, 0x0003);
}

void cs42l83_enable_hsbias_auto_clamp_off3(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_enable_hsbias_auto_clamp_off3\n");

        cs42l83_i2c_read(codec, CS42L42_HSBIAS_SC_AUTOCTL);
        cs42l83_i2c_write(codec, CS42L42_HSBIAS_SC_AUTOCTL, 0x0006);

        cs42l83_i2c_write(codec, CS42L42_HSBIAS_SC_AUTOCTL, 0x0046);
}

void cs42l83_disable_button_interrupts(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_disable_button_interrupts\n");

        cs42l83_i2c_read(codec, CS42L83_DET_INT2_STATUS);
        cs42l83_i2c_read(codec, CS42L42_DET_INT2_MASK);
        cs42l83_i2c_write(codec, CS42L42_DET_INT2_MASK, 0x00ff);
        cs42l83_i2c_write(codec, CS42L42_DET_INT2_MASK, 0x00ff);
}

void cs42l83_unplug_headset_detect_off(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_unplug_headset_detect_off\n");

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL1);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL1, 0x0072);

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL2);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL2, 0x0082);
}

void cs42l83_headset_switch_control(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_headset_switch_control\n");

        cs42l83_i2c_read(codec, CS42L42_HSDET_CTL2);
        cs42l83_i2c_write(codec, CS42L42_HSDET_CTL2, 0x0042);

        cs42l83_i2c_write(codec, CS42L42_HS_SWITCH_CTL, 0x00a6);
}

static const struct cs8409_i2c_param cs42l83_hp_disable_seq[] = {
        { CS42L83_TEST_KEY, 0x0099 },
        { CS42L83_HS_CTL_UNDOC, 0x0010 },
        { CS42L83_CLASSH_CTL, 0x0020 },
        { CS42L83_TEST_KEY, 0x0000 },
};

void cs42l83_headset_enable_off(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_headset_enable_off\n");

	cs42l83_i2c_update_bits(codec, CS42L42_HP_CTL, 0x0c, 0x0c);

	if (cs42l83_i2c_bulk_write(codec, cs42l83_hp_disable_seq,
				   ARRAY_SIZE(cs42l83_hp_disable_seq)) < 0)
		cs42l83_i2c_write(codec, CS42L83_TEST_KEY, 0x0000);
}

void cs42l83_power_off_codec_output(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_power_off_codec_output\n");

        cs42l83_i2c_update_bits(codec, CS42L42_PWR_CTL1, 0x08, 0x08);

        cs42l83_i2c_update_bits(codec, CS42L42_PWR_CTL1, 0x60, 0x60);
}

void cs42l83_power_off_codec_input(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_power_off_codec_input\n");

        cs42l83_i2c_update_bits(codec, CS42L42_PWR_CTL1, 0x04, 0x04);

        cs42l83_i2c_update_bits(codec, CS42L42_PWR_CTL1, 0x80, 0x80);
}

void cs42l83_input_set_output_sample_rate(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_input_set_output_sample_rate\n");

        cs42l83_i2c_read(codec, CS42L42_SRC_SDOUT_FS);
        cs42l83_i2c_write(codec, CS42L42_SRC_SDOUT_FS, 0x004a);
        cs42l83_i2c_read(codec, CS42L42_SP_TX_FS);
        cs42l83_i2c_write(codec, CS42L42_SP_TX_FS, 0x00ca);
        cs42l83_i2c_read(codec, CS42L42_OUT_ASRC_CLK);
        cs42l83_i2c_write(codec, CS42L42_OUT_ASRC_CLK, 0x0000);

        cs42l83_i2c_update_bits(codec, CS42L42_FS_RATE_EN, 0x02, 0x02);
}

void cs42l83_mike_setup_audio_input(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_mike_setup_audio_input\n");

        cs42l83_i2c_read(codec, CS42L42_ASP_TX_CH_AP_RES);
        cs42l83_i2c_write(codec, CS42L42_ASP_TX_CH_AP_RES, 0x000a);
        cs42l83_i2c_write(codec, CS42L42_ASP_TX_CH1_BIT_LSB, 0x0000);
        cs42l83_i2c_write(codec, CS42L42_ASP_TX_CH2_BIT_LSB, 0x0020);
}

void cs42l83_mike_enable(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_mike_enable\n");

        cs42l83_i2c_write(codec, CS42L42_ASP_TX_CH_EN, 0x0003);
        cs42l83_i2c_write(codec, CS42L42_ASP_TX_SZ_EN, 0x0001);
}

void cs42l83_mike_disable(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_mike_disable\n");

        cs42l83_i2c_write(codec, CS42L42_ASP_TX_SZ_EN, 0x0000);
        cs42l83_i2c_write(codec, CS42L42_ASP_TX_CH_EN, 0x0000);
}

void cs42l83_headset_mike_pin_enable(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_headset_mike_pin_enable\n");

        snd_hda_codec_write(codec, 0x3c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000020);

        snd_hda_codec_write(codec, 0x3c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000020);
}

void cs42l83_configure_headset_button_interrupts(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_configure_headset_button_interrupts\n");

        cs42l83_i2c_read(codec, CS42L83_DET_INT2_STATUS);
        cs42l83_i2c_read(codec, CS42L42_DET_INT2_MASK);
        cs42l83_i2c_write(codec, CS42L42_DET_INT2_MASK, 0x00dc);
}

void cs42l83_enable_hsbias_auto_clamp_off2(struct hda_codec *codec)
{
	codec_dbg(codec, "cs42l83_enable_hsbias_auto_clamp_off2\n");

        cs42l83_i2c_read(codec, CS42L42_HSBIAS_SC_AUTOCTL);
        cs42l83_i2c_write(codec, CS42L42_HSBIAS_SC_AUTOCTL, 0x0006);

        cs42l83_i2c_write(codec, CS42L42_HSBIAS_SC_AUTOCTL, 0x0046);
}

void cs42l83_hsbias_sense_on(struct hda_codec *codec)
{
        codec_dbg(codec, "cs42l83_hsbias_sense_on\n");

        cs42l83_i2c_update_bits(codec, CS42L42_HSBIAS_SC_AUTOCTL, 0x80, 0x80);
}

void cs42l83_headset_mike_adc_unmutevol(struct hda_codec *codec, int unmute)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	codec_dbg(codec, "cs42l83_headset_mike_adc_unmutevol\n");

	if (!apple)
		return;

	if (unmute) {
		unsigned int val = (apple->mic_mute || apple->mic_vol == 0) ?
				   0x9f : ((unsigned int)(s8)((int)apple->mic_vol - 97) & 0xff);

		cs42l83_i2c_update_bits(codec, CS42L42_ADC_CTL, 0x01,
					apple->mic_boost ? 0x01 : 0x00);
		cs42l83_i2c_write(codec, CS42L42_ADC_VOLUME, val);
	} else {
		cs42l83_i2c_write(codec, CS42L42_ADC_VOLUME, 0x0080);
	}
}
