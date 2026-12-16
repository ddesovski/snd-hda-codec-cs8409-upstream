// SPDX-License-Identifier: GPL-2.0-or-later
/* Apple CS8409/CS42L83 HDA core, PCM, mixer controls, jack & PM */

#include <linux/dmi.h>
#include <linux/suspend.h>
#include "cs8409-apple.h"

static const struct sub_codec cs8409_cs42l83_codec_template = {
        .addr = CS42L83_I2C_ADDR,
        .reset_gpio = CS8409_CS42L83_RESET,
        .irq_mask = CS8409_CS42L83_INT,
        .init_seq = NULL,
        .init_seq_num = 0,
        .hp_jack_in = 0,
        .mic_jack_in = 0,
        .linein_jack_in = 0,
        .paged = 1,
        .suspended = 1,
        .no_type_dect = 0,
};

static bool cs_8409_apple_lock(struct cs8409_apple_state *apple)
{
	if (WARN_ON_ONCE(READ_ONCE(apple->mutex_owner) == current))
		return false;
	mutex_lock(&apple->mutex);
	WRITE_ONCE(apple->mutex_owner, current);
	return true;
}

static void cs_8409_apple_unlock(struct cs8409_apple_state *apple, bool locked)
{
	if (!locked)
		return;
	WRITE_ONCE(apple->mutex_owner, NULL);
	mutex_unlock(&apple->mutex);
}

static void cs_8409_apple_unlock_and_report(struct hda_codec *codec, bool locked)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	bool report_jack = false;
	bool release_button = false;
	bool do_release_sync = false;
	unsigned int btn_seq = 0;

	if (!locked || !apple)
		return;
	if (apple->jack_report_pending) {
		apple->jack_report_pending = false;
		report_jack = true;
	}
	if (apple->button_release_pending) {
		apple->button_release_pending = false;
		release_button = true;
		btn_seq = apple->button_seq;
	}
	WRITE_ONCE(apple->mutex_owner, NULL);
	mutex_unlock(&apple->mutex);

	if (report_jack)
		snd_hda_jack_report_sync(codec);
	if (release_button) {
		bool relocked = cs_8409_apple_lock(apple);

		if (apple->button_seq == btn_seq) {
			snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, 0);
			do_release_sync = true;
		}
		cs_8409_apple_unlock(apple, relocked);
		if (do_release_sync)
			snd_hda_jack_report_sync(codec);
	}
}

/*
 * Apple TDM playback requires CS8409 stream/format setup before generic analog
 * setup; S32_LE/S24_LE (32-bit HDA containers) is mapped to 4ch 44.1kHz TDM.
 */
static int cs_8409_playback_pcm_prepare(struct hda_pcm_stream *hinfo,
                                struct hda_codec *codec,
                                unsigned int stream_tag,
                                unsigned int format,
                                struct snd_pcm_substream *substream)
{
        struct hda_gen_spec *spec = codec->spec;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        int err = 0;
        bool locked;

        if (!spec || !apple)
                return -ENODEV;

        snd_hda_power_up_pm(codec);
        locked = cs_8409_apple_lock(apple);

        codec_dbg(codec, "cs_8409_playback_pcm_prepare: NID=0x%x, stream=0x%x, format=0x%x\n",
                  hinfo->nid, stream_tag, format);

        cs_8409_pcm_playback_pre_prepare_hook(hinfo, codec, stream_tag, format, substream,
                               HDA_GEN_PCM_ACT_PREPARE);
        if (spec->pcm_playback_hook)
                spec->pcm_playback_hook(hinfo, codec, substream, HDA_GEN_PCM_ACT_PREPARE);

        cs_8409_apple_unlock_and_report(codec, locked);
        snd_hda_power_down_pm(codec);
        return err;
}

hda_nid_t cs_8409_get_active_capture_nid(struct hda_codec *codec,
						struct hda_pcm_stream *hinfo)
{
	struct cs8409_spec *spec = codec->spec;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (spec && spec->gen.dyn_adc_switch && apple && apple->model) {
		if (apple->jack_present && apple->have_mike)
			return CS8409_PIN_ASP2_IN_A;
		return apple->model->intmike_adc_nid;
	}
	return hinfo->nid;
}

static int cs_8409_capture_pcm_prepare(struct hda_pcm_stream *hinfo,
                               struct hda_codec *codec,
                               unsigned int stream_tag,
                               unsigned int format,
                               struct snd_pcm_substream *substream)
{
        struct cs8409_spec *spec = codec->spec;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        bool locked;
        hda_nid_t nid;

        if (!spec || !apple || !apple->model)
                return -ENODEV;

        snd_hda_power_up_pm(codec);
        locked = cs_8409_apple_lock(apple);
        nid = cs_8409_get_active_capture_nid(codec, hinfo);

        codec_dbg(codec, "cs_8409_capture_pcm_prepare: NID=0x%x (active 0x%x), stream=0x%x, format=0x%x\n",
                  hinfo->nid, nid, stream_tag, format);

        if (spec->gen.dyn_adc_switch) {
                spec->gen.cur_adc = nid;
                spec->gen.cur_adc_stream_tag = stream_tag;
                spec->gen.cur_adc_format = format;
        }

        cs_8409_pcm_capture_pre_prepare_hook(hinfo, codec, stream_tag, format, substream,
                              HDA_GEN_PCM_ACT_PREPARE);

	if (nid == apple->model->intmike_adc_nid || nid == CS8409_PIN_ASP2_IN_A)
		snd_hda_codec_setup_stream(codec, nid, stream_tag, 0, format);
	else
		dev_info(hda_codec_dev(codec), "cs_8409_capture_pcm_prepare - UNIMPLEMENTED input nid 0x%x\n", nid);

        if (spec->gen.pcm_capture_hook)
                spec->gen.pcm_capture_hook(hinfo, codec, substream, HDA_GEN_PCM_ACT_PREPARE);

        cs_8409_apple_unlock_and_report(codec, locked);
        snd_hda_power_down_pm(codec);

        return 0;
}


static const struct snd_pcm_chmap_elem cs_8409_chmap[] = {
        { .channels = 2,
          .map = { SNDRV_CHMAP_FL, SNDRV_CHMAP_FR } },
        { .channels = 4,
          .map = { SNDRV_CHMAP_FL, SNDRV_CHMAP_FR,
                   SNDRV_CHMAP_RL, SNDRV_CHMAP_RR } },
        { }
};

static int cs_8409_apple_boot_init(struct hda_codec *codec)
{
	struct hda_pcm *info = NULL;
	struct cs8409_spec *spec = codec->spec;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple || !apple->model)
		return -ENODEV;

	codec_dbg(codec, "cs_8409_apple_boot_init\n");

	list_for_each_entry(info, &codec->pcm_list_head, list) {
		int stream;

		for (stream = 0; stream < 2; stream++) {
			struct hda_pcm_stream *hinfo = &info->stream[stream];

			if (stream == SNDRV_PCM_STREAM_PLAYBACK && hinfo->nid == 0x02) {
				hinfo->rates = SNDRV_PCM_RATE_44100;
				hinfo->formats = SNDRV_PCM_FMTBIT_S32_LE | SNDRV_PCM_FMTBIT_S24_LE;
				hinfo->ops.prepare = cs_8409_playback_pcm_prepare;
			} else if (stream == SNDRV_PCM_STREAM_CAPTURE &&
				   (hinfo->nid == apple->model->intmike_adc_nid ||
				    hinfo->nid == CS8409_PIN_ASP2_IN_A ||
				    (spec->gen.dyn_adc_switch && hinfo->substreams > 0))) {
				hinfo->rates = SNDRV_PCM_RATE_44100;
				/* HDA DMA always uses 32-bit sample containers */
				hinfo->formats = SNDRV_PCM_FMTBIT_S32_LE | SNDRV_PCM_FMTBIT_S24_LE;
				hinfo->ops.prepare = cs_8409_capture_pcm_prepare;
			}
		}
	}

	return 0;
}

int cs8409_apple_init(struct hda_codec *codec)
{
	codec_dbg(codec, "cs8409_apple_init\n");
	return 0;
}

static void cs_8409_apple_save_gpio_state(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int gpio_mask, gpio_dir;

	if (!apple)
		return;
	gpio_mask = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_MASK, 0);
	gpio_dir = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DIRECTION, 0);
	if (gpio_mask == 0xffffffff || gpio_dir == 0xffffffff) {
		codec_warn(codec, "cs_8409_apple_save_gpio_state: GPIO verb read failed\n");
		return;
	}
	apple->boot_gpio_mask = gpio_mask;
	apple->boot_gpio_dir = gpio_dir;
}

static bool cs_8409_apple_lost_state(struct hda_codec *codec)
{
	struct cs8409_spec *spec = codec->spec;
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int gpio_mask, gpio_dir;

	if (!spec || !apple)
		return false;
	gpio_mask = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_MASK, 0);
	gpio_dir = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DIRECTION, 0);
	if (gpio_mask == 0xffffffff || gpio_dir == 0xffffffff) {
		codec_warn(codec, "cs_8409_apple_lost_state: GPIO verb read failed\n");
		return false;
	}
	if (!apple->boot_gpio_mask)
		return (gpio_dir & 0x02) == 0 ||
		       (gpio_mask & spec->gpio_mask) != spec->gpio_mask;
	if (gpio_mask == apple->boot_gpio_mask && gpio_dir == apple->boot_gpio_dir)
		return false;
	codec_dbg(codec, "cs_8409_apple_lost_state: mask=0x%02x dir=0x%02x (expected 0x%02x/0x%02x)\n",
		  gpio_mask, gpio_dir, apple->boot_gpio_mask, apple->boot_gpio_dir);
	return true;
}

static int cs_8409_apple_apply_hp_vol(struct hda_codec *codec, unsigned int ch);

static const struct cs8409_apple_model cs8409_apple_imac_model = {
	.amp_type = CS8409_APPLE_AMP_TAS5764,
	.amp_addrs = { 0xd8, 0xda, 0xdc, 0xde },
	.gpio_mask = 0x0f,
	.gpio_ur_mask = 0x0d,
	.cs42l83_reset_mask = 0x0f,
	.amp_gpio_dir = 0x12,
	.amp_gpio_data = 0x12,
	.amp_gpio_mask = 0x1f,
	.spk_id_gpio_masks = { 0x08, 0x0c },
	.tip_sense_invert = true,
	.has_hw_spk_vol = true,
	.intmike_nid = CS8409_CS42L83_IMAC_MIC_PIN_NID,
	.intmike_adc_nid = CS8409_PIN_DMIC2,
	.linein_nid = CS8409_CS42L83_IMAC_LINEIN_PIN_NID,
	.linein_amp_nid = CS8409_CS42L83_IMAC_LINEIN_ADC_PIN_NID,
	.reg9_intmike_dmic_mo = 0x0080,
	.reg82_intmike_dmic_scl = 0x0002,
	.reg82_linein_dmic_scl = 0x0001,
};

static const struct cs8409_apple_model cs8409_apple_mbp_ssm_model = {
	.amp_type = CS8409_APPLE_AMP_SSM3515,
	.amp_addrs = { 0x28, 0x2a, 0x2c, 0x2e },
	.gpio_mask = 0x0f,
	.gpio_ur_mask = 0x0d,
	.cs42l83_reset_mask = 0x0f,
	.spk_id_gpio_masks = { 0x04, 0 },
	.intmike_nid = CS8409_CS42L83_MACBOOK_MIC_PIN_NID,
	.intmike_adc_nid = CS8409_PIN_DMIC1,
	.linein_nid = CS8409_CS42L83_MACBOOK_LINEIN_PIN_NID,
	.linein_amp_nid = CS8409_CS42L83_MACBOOK_LINEIN_ADC_PIN_NID,
	.reg9_intmike_dmic_mo = 0x0020,
	.reg82_intmike_dmic_scl = 0x0001,
	.reg82_linein_dmic_scl = 0x0002,
};

static const struct cs8409_apple_model cs8409_apple_mbp_max_model = {
	.amp_type = CS8409_APPLE_AMP_MAX98706,
	.amp_addrs = { 0x64, 0x62, 0x74, 0x72 },
	.gpio_mask = 0x07,
	.gpio_ur_mask = 0x05,
	.cs42l83_reset_mask = 0x07,
	.amp_gpio_dir = 0x22,
	.amp_gpio_data = 0x22,
	.amp_gpio_mask = 0x27,
	.spk_id_gpio_masks = { 0x04, 0 },
	.intmike_nid = CS8409_CS42L83_MACBOOK_MIC_PIN_NID,
	.intmike_adc_nid = CS8409_PIN_DMIC1,
	.linein_nid = CS8409_CS42L83_MACBOOK_LINEIN_PIN_NID,
	.linein_amp_nid = CS8409_CS42L83_MACBOOK_LINEIN_ADC_PIN_NID,
	.reg9_intmike_dmic_mo = 0x0020,
	.reg82_intmike_dmic_scl = 0x0001,
	.reg82_linein_dmic_scl = 0x0002,
};

static const struct cs8409_apple_model *cs8409_apple_lookup_model(unsigned int subsystem_id)
{
	switch (subsystem_id) {
	case 0x106b0e00:
	case 0x106b0f00:
	case 0x106b1000:
		return &cs8409_apple_imac_model;
	case 0x106b3300:
	case 0x106b3600:
		return &cs8409_apple_mbp_ssm_model;
	case 0x106b3900:
		return &cs8409_apple_mbp_max_model;
	default:
		return NULL;
	}
}

void cs_8409_apple_mute_hp(struct hda_codec *codec)
{
        cs42l83_i2c_write(codec, CS42L42_MIXER_CHA_VOL, 0x3f);
        cs42l83_i2c_write(codec, CS42L42_MIXER_CHB_VOL, 0x3f);
        cs42l83_headset_enable_off(codec);
        cs42l83_power_off_codec_output(codec);
}

void cs_8409_apple_unmute_hp(struct hda_codec *codec)
{
        cs42l83_set_power_state_on(codec, 0);
        if (cs_8409_apple_apply_hp_vol(codec, 0) < 0 ||
            cs_8409_apple_apply_hp_vol(codec, 1) < 0)
                return;
        cs42l83_headset_enable_on(codec);
}

static void cs_8409_apple_resume_jack_work(struct work_struct *work)
{
	struct cs8409_apple_state *apple = container_of(work, struct cs8409_apple_state, resume_jack_work);
	struct hda_codec *codec = apple->codec;
	bool locked;

	if (!codec)
		return;

	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(apple);
	cs_8409_apple_reconcile_jack(codec);
	cs_8409_apple_unlock_and_report(codec, locked);
	snd_hda_power_down_pm(codec);
}

static int cs_8409_apple_pm_notify(struct notifier_block *nb,
				   unsigned long action, void *data)
{
	struct cs8409_apple_state *apple = container_of(nb, struct cs8409_apple_state, pm_nb);

	if (action == PM_POST_SUSPEND || action == PM_POST_HIBERNATION)
		queue_work(system_wq, &apple->resume_jack_work);
	return NOTIFY_DONE;
}

int cs8409_apple_resume(struct hda_codec *codec)
{
        struct cs8409_spec *spec = codec->spec;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        bool locked;

        if (!spec || !apple)
                return 0;

        codec_dbg(codec, "cs8409_apple_resume\n");

#ifdef CS8409_NEW_HDA_OPS
        cs8409_apple_init(codec);
#else
	if (codec->patch_ops.init)
		codec->patch_ops.init(codec);
#endif

        locked = cs_8409_apple_lock(apple);
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_POWER_STATE, AC_PWRST_D0);
        snd_hda_regmap_sync(codec);
        WRITE_ONCE(apple->cs42l83_codec.suspended, 0);
        cs8409_i2c_reset_cache(codec);

        if (cs_8409_apple_lost_state(codec)) {
                apple->button_release_pending = false;
                snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, 0);
                cs_8409_set_headset_input_src(codec, false);
                apple->headset_phase = 0;
                WRITE_ONCE(apple->jack_present, 0);
                WRITE_ONCE(apple->have_mike, 0);
                apple->have_buttons = 0;
                apple->headset_play_format_setup_needed = 1;
                apple->headset_capture_format_setup_needed = 1;
                apple->play_init_count = 0;
                apple->capture_init_count = 0;
                apple->playing = 0;
                apple->capturing = 0;
                apple->capturing_headset = 0;
                apple->block_unsol = 0;

                if (cs_8409_boot_setup(codec) == 0)
                        cs_8409_apple_save_gpio_state(codec);
                else
                        codec_err(codec, "cs8409_apple_resume: boot setup failed\n");

                apple->block_unsol = 0;
                apple->headset_phase = 2;

                cs_8409_cs42l83_mark_jack(codec);
                apple->jack_report_pending = true;
        } else {
                snd_hda_codec_write(codec, codec->core.afg, 0,
                                    AC_VERB_SET_GPIO_UNSOLICITED_RSP_MASK,
                                    CS8409_CS42L83_INT);
                if (cs_8409_apple_jack_changed(codec)) {
                        queue_work(system_wq, &apple->resume_jack_work);
                } else if (apple->jack_present && apple->playing &&
                           apple->headset_play_format_setup_needed == 0) {
                        cs_8409_apple_unmute_hp(codec);
                }
        }
        cs_8409_apple_unlock_and_report(codec, locked);

        return 0;
}

int cs8409_apple_suspend(struct hda_codec *codec)
{
        struct cs8409_spec *spec = codec->spec;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        bool locked;

        codec_dbg(codec, "cs8409_apple_suspend\n");
        if (!spec || !apple)
                return 0;
        cancel_work_sync(&apple->resume_jack_work);
        locked = cs_8409_apple_lock(apple);
        snd_hda_codec_write(codec, codec->core.afg, 0,
                            AC_VERB_SET_GPIO_UNSOLICITED_RSP_MASK, 0);
        if (apple->jack_present)
                cs_8409_apple_mute_hp(codec);
        WRITE_ONCE(apple->cs42l83_codec.suspended, 1);
        cancel_delayed_work_sync(&spec->i2c_clk_work);
        cs8409_disable_i2c_clock(codec);
        cs_8409_apple_unlock(apple, locked);
        return 0;
}

int cs8409_apple_check_power_status(struct hda_codec *codec, hda_nid_t nid)
{
        return 0;
}


static const struct hda_jack_keymap cs_8409_headset_keymap[] = {
	{ SND_JACK_BTN_0, KEY_PLAYPAUSE },
	{ SND_JACK_BTN_1, KEY_VOLUMEUP },
	{ SND_JACK_BTN_2, KEY_VOLUMEDOWN },
	{}
};

int cs8409_apple_build_controls(struct hda_codec *codec)
{
	int err;

	codec_dbg(codec, "cs8409_apple_build_controls\n");

	err = cs_8409_apple_boot_init(codec);
	if (err < 0)
		return err;

	err = snd_hda_jack_add_kctl(codec, CS8409_CS42L83_HP_PIN_NID, "Headphone", false,
				    SND_JACK_HEADPHONE, cs_8409_headset_keymap);
	if (err < 0)
		return err;

	err = snd_hda_gen_build_controls(codec);
	if (err < 0)
		return err;
	snd_hda_apply_fixup(codec, HDA_FIXUP_ACT_BUILD);

	return 0;
}

int cs8409_apple_build_pcms(struct hda_codec *codec)
{
	int retval;
	struct hda_pcm *pcm;

	codec_dbg(codec, "cs8409_apple_build_pcms\n");

	retval = snd_hda_gen_build_pcms(codec);
	if (retval < 0)
		return retval;

	list_for_each_entry(pcm, &codec->pcm_list_head, list) {
		if (pcm && pcm->stream[SNDRV_PCM_STREAM_PLAYBACK].channels_max == 4)
			pcm->stream[SNDRV_PCM_STREAM_PLAYBACK].chmap = cs_8409_chmap;
	}

	return 0;
}

void cs_8409_cs42l83_mark_jack(struct hda_codec *codec)
{
        struct hda_jack_tbl *event;

        event = snd_hda_jack_tbl_get_mst(codec, CS8409_CS42L83_HP_PIN_NID, 0);
        if (event)
                event->jack_dirty = 1;

        event = snd_hda_jack_tbl_get_mst(codec, CS8409_CS42L83_HP_MIC_PIN_NID, 0);
        if (event)
                event->jack_dirty = 1;
}

void cs_8409_cs42l83_jack_report_sync(struct hda_codec *codec)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (apple && READ_ONCE(apple->mutex_owner) == current) {
                apple->jack_report_pending = true;
                return;
        }
        snd_hda_jack_report_sync(codec);
}

void cs8409_apple_unsol_event(struct hda_codec *codec, unsigned int res)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        bool locked;

        if (!apple)
                return;

        snd_hda_power_up_pm(codec);
        locked = cs_8409_apple_lock(apple);
        codec_dbg(codec, "cs8409_apple_unsol_event UNSOL 0x%08x tag 0x%02x\n",
                  res, (res & AC_UNSOL_RES_TAG) >> AC_UNSOL_RES_TAG_SHIFT);
        cs_8409_cs42l83_unsolicited_response(codec, res);
        cs_8409_apple_unlock_and_report(codec, locked);
        snd_hda_power_down_pm(codec);
}

static int cs8409_cs42l83_exec_verb(struct hdac_device *dev, unsigned int cmd, unsigned int flags,
                                    unsigned int *res);

void cs8409_apple_free(struct hda_codec *codec)
{
        struct cs8409_spec *spec = codec->spec;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);

        if (spec) {
                if (codec->core.afg) {
                        snd_hda_codec_write(codec, codec->core.afg, 0,
                                            AC_VERB_SET_GPIO_UNSOLICITED_RSP_MASK, 0);
                        snd_hda_codec_write(codec, codec->core.afg, 0,
                                            AC_VERB_SET_UNSOLICITED_ENABLE, 0);
                }

                if (apple && apple->pm_nb_registered) {
                        unregister_pm_notifier(&apple->pm_nb);
                        apple->pm_nb_registered = false;
                }

                if (codec->bus)
                        flush_work(&codec->bus->core.unsol_work);

                if (apple)
                        cancel_work_sync(&apple->resume_jack_work);

                /* Cancel i2c clock disable timer, and disable clock if left enabled */
                cancel_delayed_work_sync(&spec->i2c_clk_work);
                cs8409_disable_i2c_clock(codec);

                /* Restore original exec_verb before freeing spec to avoid UAF */
                if (spec->exec_verb && codec->core.exec_verb == cs8409_cs42l83_exec_verb)
                        codec->core.exec_verb = spec->exec_verb;
                if (spec->num_scodecs > 0 && spec->scodecs[CS8409_CODEC0]) {
                        WRITE_ONCE(spec->scodecs[CS8409_CODEC0]->suspended, 1);
                        WRITE_ONCE(spec->scodecs[CS8409_CODEC0]->codec, NULL);
                        spec->scodecs[CS8409_CODEC0] = NULL;
                }

                WRITE_ONCE(spec->apple, NULL);
                kfree(apple);
        }

	snd_hda_gen_free(codec);
}


// note this must come after any function definitions used

#ifndef CS8409_NEW_HDA_OPS
static const struct hda_codec_ops cs_8409_apple_patch_ops = {
	.build_controls = cs8409_apple_build_controls,
	.build_pcms = cs8409_apple_build_pcms,
	.init = cs8409_apple_init,
	.free = cs8409_apple_free,
	.unsol_event = cs8409_apple_unsol_event,
#ifdef CONFIG_PM
        .resume = cs8409_apple_resume,
        .suspend = cs8409_apple_suspend,
        .check_power_status = cs8409_apple_check_power_status,
#endif
};
#endif


static int cs_8409_apple_parse_auto_config(struct hda_codec *codec)
{
	struct cs8409_spec *spec = codec->spec;
	int err;
	int i;

	err = snd_hda_parse_pin_defcfg(codec, &spec->gen.autocfg, NULL, 0);
	if (err < 0)
		return err;

	err = snd_hda_gen_parse_auto_config(codec, &spec->gen.autocfg);
	if (err < 0)
		return err;

	/* Keep the ADCs powered up when dynamically switchable */
	if (spec->gen.dyn_adc_switch) {
		unsigned int done = 0;
		for (i = 0; i < spec->gen.input_mux.num_items; i++) {
			int idx = spec->gen.dyn_adc_idx[i];
			if (idx < 0 || idx >= ARRAY_SIZE(spec->gen.adc_nids) || idx >= 32)
				continue;
			if (done & (1U << idx))
				continue;
			snd_hda_gen_fix_pin_power(codec,
						  spec->gen.adc_nids[idx]);
			done |= 1U << idx;
		}
	}

	return 0;
}

static const struct hda_pintbl imac_live_reset_pincfgs[] = {
	{ 0x24, 0x90100110 }, /* internal speaker, channel 0 */
	{ 0x25, 0x90100111 }, /* internal speaker, channel 1 */
	{ 0x2c, 0x002b4020 }, /* headphone output */
	{ 0x3c, 0x00ab9030 }, /* headset microphone */
	{ 0x45, 0x90a00100 }, /* internal microphone */
	{ }
};

static const struct hda_pintbl mbp_live_reset_pincfgs[] = {
	{ 0x24, 0x90100110 }, /* internal speaker, channel 0 */
	{ 0x25, 0x90100111 }, /* internal speaker, channel 1 */
	{ 0x2c, 0x002b4020 }, /* headphone output */
	{ 0x3c, 0x00ab9030 }, /* headset microphone */
	{ 0x44, 0xa0a60100 }, /* internal microphone */
	{ }
};

/*
 * Apple firmware sets the CS8409 subsystem ID and pin defaults once at cold
 * boot. A controller reset or deep sleep re-probe can revert the chip back to
 * its vendor ID (0x10138409) and unconnected pin defaults; preserve the initial
 * firmware state (or fall back to DMI product name) so Apple quirks still match.
 */
static DEFINE_MUTEX(cs8409_apple_fw_lock);
static unsigned int cs8409_apple_fw_ssid;
static struct {
	hda_nid_t nid;
	unsigned int cfg;
} cs8409_apple_fw_pins[64];
static int cs8409_apple_fw_npins;

static const struct {
	const char *product;
	unsigned int subsystem_id;
} cs8409_apple_dmi_ssids[] = {
	{ "iMac18,1",       0x106b0e00 },
	{ "iMac18,2",       0x106b0f00 },
	{ "iMac18,3",       0x106b1000 },
	{ "iMac19,1",       0x106b1000 },
	{ "iMac19,2",       0x106b1000 },
	{ "MacBookPro13,1", 0x106b3300 },
	{ "MacBookPro14,1", 0x106b3300 },
	{ "MacBookPro13,2", 0x106b3600 },
	{ "MacBookPro14,2", 0x106b3600 },
	{ "MacBookPro13,3", 0x106b3900 },
	{ "MacBookPro14,3", 0x106b3900 },
};

void cs8409_apple_sync_fw_state(struct hda_codec *codec)
{
	const struct hda_pincfg *pin;
	unsigned int ssid;
	int i;

	mutex_lock(&cs8409_apple_fw_lock);
	if ((codec->core.subsystem_id >> 16) == 0x106b) {
		cs8409_apple_fw_ssid = codec->core.subsystem_id;
		cs8409_apple_fw_npins = 0;
		snd_array_for_each(&codec->init_pins, i, pin) {
			if (cs8409_apple_fw_npins >= ARRAY_SIZE(cs8409_apple_fw_pins))
				break;
			cs8409_apple_fw_pins[cs8409_apple_fw_npins].nid = pin->nid;
			cs8409_apple_fw_pins[cs8409_apple_fw_npins].cfg = pin->cfg;
			cs8409_apple_fw_npins++;
		}
	} else if (codec->core.subsystem_id == codec->core.vendor_id) {
		ssid = cs8409_apple_fw_ssid;
		if (!ssid && dmi_match(DMI_SYS_VENDOR, "Apple Inc.")) {
			for (i = 0; i < ARRAY_SIZE(cs8409_apple_dmi_ssids); i++) {
				if (dmi_match(DMI_PRODUCT_NAME,
					      cs8409_apple_dmi_ssids[i].product)) {
					ssid = cs8409_apple_dmi_ssids[i].subsystem_id;
					break;
				}
			}
		}
		if (ssid) {
			codec_info(codec,
				   "Apple firmware setup lost (subsystem_id 0x%08x), restoring 0x%08x\n",
				   codec->core.subsystem_id, ssid);
			codec->core.subsystem_id = ssid;
			if (cs8409_apple_fw_npins > 0) {
				for (i = 0; i < cs8409_apple_fw_npins; i++)
					snd_hda_codec_set_pincfg(codec,
								 cs8409_apple_fw_pins[i].nid,
								 cs8409_apple_fw_pins[i].cfg);
			} else if (ssid == 0x106b1000 || ssid == 0x106b0f00 ||
				   ssid == 0x106b0e00) {
				snd_hda_apply_pincfgs(codec, imac_live_reset_pincfgs);
			} else {
				snd_hda_apply_pincfgs(codec, mbp_live_reset_pincfgs);
			}
		}
	}
	mutex_unlock(&cs8409_apple_fw_lock);
}


static void cs_8409_automute(struct hda_codec *codec)
{
	dev_dbg(hda_codec_dev(codec), "cs_8409_automute called\n");
}

static void cs_8409_playback_pcm_hook_cleanup_locked(struct hda_pcm_stream *hinfo,
                                struct hda_codec *codec, struct snd_pcm_substream *substream, int action)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        bool locked = false;
        bool pm_up = false;

        if (!apple)
                return;

        if (action == HDA_GEN_PCM_ACT_OPEN || action == HDA_GEN_PCM_ACT_CLEANUP ||
            (action == HDA_GEN_PCM_ACT_PREPARE && READ_ONCE(apple->mutex_owner) != current)) {
                snd_hda_power_up_pm(codec);
                pm_up = true;
                locked = cs_8409_apple_lock(apple);
        }
        cs_8409_playback_pcm_hook(hinfo, codec, substream, action);
        cs_8409_apple_unlock_and_report(codec, locked);
        if (pm_up)
                snd_hda_power_down_pm(codec);
}

static void cs_8409_capture_pcm_hook_cleanup_locked(struct hda_pcm_stream *hinfo,
                                struct hda_codec *codec, struct snd_pcm_substream *substream, int action)
{
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        bool locked = false;
        bool pm_up = false;

        if (!apple)
                return;

        if (action == HDA_GEN_PCM_ACT_OPEN || action == HDA_GEN_PCM_ACT_CLEANUP ||
            (action == HDA_GEN_PCM_ACT_PREPARE && READ_ONCE(apple->mutex_owner) != current)) {
                snd_hda_power_up_pm(codec);
                pm_up = true;
                locked = cs_8409_apple_lock(apple);
        }
        cs_8409_capture_pcm_hook(hinfo, codec, substream, action);
        cs_8409_apple_unlock_and_report(codec, locked);
        if (pm_up)
                snd_hda_power_down_pm(codec);
}

static int cs8409_cs42l83_exec_verb(struct hdac_device *dev, unsigned int cmd, unsigned int flags,
                                    unsigned int *res)
{
        struct hda_codec *codec = container_of(dev, struct hda_codec, core);
        struct cs8409_spec *spec = codec->spec;
        struct cs8409_apple_state *apple = cs8409_apple_state(codec);
        unsigned int nid = ((cmd >> 20) & 0x07f);
        unsigned int verb = ((cmd >> 8) & 0x0fff);

        if (!spec || !apple || !apple->model)
                return -ENODEV;

        if (verb == AC_VERB_GET_PIN_SENSE) {
                if (nid == CS8409_CS42L83_HP_PIN_NID ||
                    (apple->model->linein_nid && nid == apple->model->linein_nid)) {
                        int present = READ_ONCE(apple->jack_present);

                        codec_dbg(codec, "cs 8409 exec verb pin sense 0x%04x %d\n", nid, present);
                        if (res)
                                *res = present ? AC_PINSENSE_PRESENCE : 0;
                        return 0;
                } else if (nid == CS8409_CS42L83_HP_MIC_PIN_NID) {
                        int present = READ_ONCE(apple->jack_present) && READ_ONCE(apple->have_mike);

                        codec_dbg(codec, "cs 8409 exec verb pin sense 0x%04x %d\n", nid, present);
                        if (res)
                                *res = present ? AC_PINSENSE_PRESENCE : 0;
                        return 0;
                }
        }

        if (!spec->exec_verb)
                return -ENODEV;

        return spec->exec_verb(dev, cmd, flags, res);
}

static struct cs8409_spec *cs8409_apple_alloc_spec(struct hda_codec *codec)
{
	struct cs8409_spec *spec;
	struct cs8409_apple_state *apple;

	spec = kzalloc(sizeof(*spec), GFP_KERNEL);
	if (!spec)
		return NULL;
	apple = kzalloc(sizeof(*apple), GFP_KERNEL);
	if (!apple) {
		kfree(spec);
		return NULL;
	}

	codec->spec = spec;
	spec->codec = codec;
	spec->apple = apple;
	apple->codec = codec;

	codec->power_save_node = 0;
	mutex_init(&apple->mutex);
	apple->mutex_owner = NULL;
	mutex_init(&spec->i2c_mux);
	INIT_DELAYED_WORK(&spec->i2c_clk_work, cs8409_disable_i2c_clock_worker);
	INIT_WORK(&apple->resume_jack_work, cs_8409_apple_resume_jack_work);
	apple->pm_nb.notifier_call = cs_8409_apple_pm_notify;
	snd_hda_gen_spec_init(&spec->gen);

	return spec;
}

static const DECLARE_TLV_DB_SCALE(cs8409_apple_spk_db_scale, -10350, 50, 1);
static const DECLARE_TLV_DB_SCALE(cs8409_apple_hp_db_scale, -6300, 100, 1);
static const DECLARE_TLV_DB_SCALE(cs8409_apple_mic_db_scale, -9700, 100, 1);
static const DECLARE_TLV_DB_SCALE(cs8409_apple_mic_boost_db_scale, 0, 2000, 0);

static int cs_8409_apple_apply_spk_vol(struct hda_codec *codec, unsigned int ch)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	const struct cs8409_apple_model *model;
	unsigned int val;
	int err;

	if (!apple || !apple->model ||
	    apple->model->amp_type != CS8409_APPLE_AMP_TAS5764 ||
	    ch >= ARRAY_SIZE(apple->spk_vol))
		return -EINVAL;

	model = apple->model;
	val = apple->spk_mute[ch] ? 0x00 : apple->spk_vol[ch];

	err = cs8409_i2c_write_unpaged(codec, model->amp_addrs[ch * 2], TAS5764_CH_VOL, val);
	if (err < 0)
		return err;
	return cs8409_i2c_write_unpaged(codec, model->amp_addrs[ch * 2 + 1], TAS5764_CH_VOL, val);
}

static int cs_8409_apple_spk_vol_info(struct snd_kcontrol *kcontrol,
				      struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 2;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = 0xcf;
	uinfo->value.integer.step = 1;
	return 0;
}

static int cs_8409_apple_spk_vol_get(struct snd_kcontrol *kcontrol,
				     struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return -ENODEV;

	ucontrol->value.integer.value[0] = READ_ONCE(apple->spk_vol[0]);
	ucontrol->value.integer.value[1] = READ_ONCE(apple->spk_vol[1]);
	return 0;
}

static int cs_8409_apple_spk_vol_put(struct snd_kcontrol *kcontrol,
				     struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int ch;
	int err, changed = 0;
	bool locked;

	if (!apple)
		return -ENODEV;

	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(apple);
	for (ch = 0; ch < 2; ch++) {
		long val = clamp_t(long, ucontrol->value.integer.value[ch], 0, 0xcf);
		unsigned int old_val = apple->spk_vol[ch];

		if (old_val != (unsigned int)val) {
			WRITE_ONCE(apple->spk_vol[ch], (unsigned int)val);
			if (apple->playing && !apple->jack_present) {
				err = cs_8409_apple_apply_spk_vol(codec, ch);
				if (err < 0) {
					WRITE_ONCE(apple->spk_vol[ch], old_val);
					changed = err;
					break;
				}
			}
			changed = 1;
		}
	}
	cs_8409_apple_unlock(apple, locked);
	snd_hda_power_down_pm(codec);
	return changed;
}

static int cs_8409_apple_spk_sw_get(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return -ENODEV;

	ucontrol->value.integer.value[0] = !READ_ONCE(apple->spk_mute[0]);
	ucontrol->value.integer.value[1] = !READ_ONCE(apple->spk_mute[1]);
	return 0;
}

static int cs_8409_apple_spk_sw_put(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int ch;
	int err, changed = 0;
	bool locked;

	if (!apple)
		return -ENODEV;

	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(apple);
	for (ch = 0; ch < 2; ch++) {
		unsigned int mute = !ucontrol->value.integer.value[ch];
		unsigned int old_mute = apple->spk_mute[ch];

		if (old_mute != mute) {
			WRITE_ONCE(apple->spk_mute[ch], mute);
			if (apple->playing && !apple->jack_present) {
				err = cs_8409_apple_apply_spk_vol(codec, ch);
				if (err < 0) {
					WRITE_ONCE(apple->spk_mute[ch], old_mute);
					changed = err;
					break;
				}
			}
			changed = 1;
		}
	}
	cs_8409_apple_unlock(apple, locked);
	snd_hda_power_down_pm(codec);
	return changed;
}

static const struct snd_kcontrol_new cs_8409_apple_spk_vol_ctrl = {
	.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
	.access = SNDRV_CTL_ELEM_ACCESS_READWRITE | SNDRV_CTL_ELEM_ACCESS_TLV_READ,
	.info = cs_8409_apple_spk_vol_info,
	.get = cs_8409_apple_spk_vol_get,
	.put = cs_8409_apple_spk_vol_put,
	.tlv = { .p = cs8409_apple_spk_db_scale },
};

static const struct snd_kcontrol_new cs_8409_apple_spk_sw_ctrl = {
	.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
	.info = snd_ctl_boolean_stereo_info,
	.get = cs_8409_apple_spk_sw_get,
	.put = cs_8409_apple_spk_sw_put,
};

static int cs_8409_apple_apply_hp_vol(struct hda_codec *codec, unsigned int ch)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int reg, val;

	if (!apple || ch >= ARRAY_SIZE(apple->hp_vol))
		return -EINVAL;

	reg = (ch == 0) ? CS42L42_MIXER_CHA_VOL : CS42L42_MIXER_CHB_VOL;
	val = (apple->hp_mute[ch] || apple->hp_vol[ch] == 0) ?
	      0x3f : (63 - apple->hp_vol[ch]);

	return cs42l83_i2c_write(codec, reg, val);
}

static int cs_8409_apple_hp_vol_info(struct snd_kcontrol *kcontrol,
				     struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 2;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = 63;
	uinfo->value.integer.step = 1;
	return 0;
}

static int cs_8409_apple_hp_vol_get(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return -ENODEV;

	ucontrol->value.integer.value[0] = READ_ONCE(apple->hp_vol[0]);
	ucontrol->value.integer.value[1] = READ_ONCE(apple->hp_vol[1]);
	return 0;
}

static int cs_8409_apple_hp_vol_put(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int ch;
	int err, changed = 0;
	bool locked;

	if (!apple)
		return -ENODEV;

	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(apple);
	for (ch = 0; ch < 2; ch++) {
		long val = clamp_t(long, ucontrol->value.integer.value[ch], 0, 63);
		unsigned int old_val = apple->hp_vol[ch];

		if (old_val != (unsigned int)val) {
			WRITE_ONCE(apple->hp_vol[ch], (unsigned int)val);
			if (apple->playing && apple->jack_present) {
				err = cs_8409_apple_apply_hp_vol(codec, ch);
				if (err < 0) {
					WRITE_ONCE(apple->hp_vol[ch], old_val);
					changed = err;
					break;
				}
			}
			changed = 1;
		}
	}
	cs_8409_apple_unlock(apple, locked);
	snd_hda_power_down_pm(codec);
	return changed;
}

static int cs_8409_apple_hp_sw_get(struct snd_kcontrol *kcontrol,
				   struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return -ENODEV;

	ucontrol->value.integer.value[0] = !READ_ONCE(apple->hp_mute[0]);
	ucontrol->value.integer.value[1] = !READ_ONCE(apple->hp_mute[1]);
	return 0;
}

static int cs_8409_apple_hp_sw_put(struct snd_kcontrol *kcontrol,
				   struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int ch;
	int err, changed = 0;
	bool locked;

	if (!apple)
		return -ENODEV;

	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(apple);
	for (ch = 0; ch < 2; ch++) {
		unsigned int mute = !ucontrol->value.integer.value[ch];
		unsigned int old_mute = apple->hp_mute[ch];

		if (old_mute != mute) {
			WRITE_ONCE(apple->hp_mute[ch], mute);
			if (apple->playing && apple->jack_present) {
				err = cs_8409_apple_apply_hp_vol(codec, ch);
				if (err < 0) {
					WRITE_ONCE(apple->hp_mute[ch], old_mute);
					changed = err;
					break;
				}
			}
			changed = 1;
		}
	}
	cs_8409_apple_unlock(apple, locked);
	snd_hda_power_down_pm(codec);
	return changed;
}

static const struct snd_kcontrol_new cs_8409_apple_hp_vol_ctrl = {
	.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
	.access = SNDRV_CTL_ELEM_ACCESS_READWRITE | SNDRV_CTL_ELEM_ACCESS_TLV_READ,
	.info = cs_8409_apple_hp_vol_info,
	.get = cs_8409_apple_hp_vol_get,
	.put = cs_8409_apple_hp_vol_put,
	.tlv = { .p = cs8409_apple_hp_db_scale },
};

static const struct snd_kcontrol_new cs_8409_apple_hp_sw_ctrl = {
	.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
	.info = snd_ctl_boolean_stereo_info,
	.get = cs_8409_apple_hp_sw_get,
	.put = cs_8409_apple_hp_sw_put,
};

static int cs_8409_apple_apply_mic_vol(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int val;

	if (!apple)
		return -EINVAL;

	val = (apple->mic_mute || apple->mic_vol == 0) ?
	      0x9f : ((unsigned int)(s8)((int)apple->mic_vol - 97) & 0xff);

	return cs42l83_i2c_write(codec, CS42L42_ADC_VOLUME, val);
}

static int cs_8409_apple_apply_mic_boost(struct hda_codec *codec)
{
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return -EINVAL;

	return cs42l83_i2c_update_bits(codec, CS42L42_ADC_CTL, 0x01,
				       apple->mic_boost ? 0x01 : 0x00);
}

static int cs_8409_apple_mic_vol_info(struct snd_kcontrol *kcontrol,
				      struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 1;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = 109;
	uinfo->value.integer.step = 1;
	return 0;
}

static int cs_8409_apple_mic_vol_get(struct snd_kcontrol *kcontrol,
				     struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return -ENODEV;

	ucontrol->value.integer.value[0] = READ_ONCE(apple->mic_vol);
	return 0;
}

static int cs_8409_apple_mic_vol_put(struct snd_kcontrol *kcontrol,
				     struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int old_val;
	long val;
	int err, changed = 0;
	bool locked;

	if (!apple)
		return -ENODEV;

	val = clamp_t(long, ucontrol->value.integer.value[0], 0, 109);
	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(apple);
	old_val = apple->mic_vol;
	if (old_val != (unsigned int)val) {
		WRITE_ONCE(apple->mic_vol, (unsigned int)val);
		if (apple->capturing && apple->capturing_headset) {
			err = cs_8409_apple_apply_mic_vol(codec);
			if (err < 0) {
				WRITE_ONCE(apple->mic_vol, old_val);
				changed = err;
				goto out;
			}
		}
		changed = 1;
	}
out:
	cs_8409_apple_unlock(apple, locked);
	snd_hda_power_down_pm(codec);
	return changed;
}

static int cs_8409_apple_mic_sw_get(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return -ENODEV;

	ucontrol->value.integer.value[0] = !READ_ONCE(apple->mic_mute);
	return 0;
}

static int cs_8409_apple_mic_sw_put(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int mute, old_mute;
	int err, changed = 0;
	bool locked;

	if (!apple)
		return -ENODEV;

	mute = !ucontrol->value.integer.value[0];
	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(apple);
	old_mute = apple->mic_mute;
	if (old_mute != mute) {
		WRITE_ONCE(apple->mic_mute, mute);
		if (apple->capturing && apple->capturing_headset) {
			err = cs_8409_apple_apply_mic_vol(codec);
			if (err < 0) {
				WRITE_ONCE(apple->mic_mute, old_mute);
				changed = err;
				goto out;
			}
		}
		changed = 1;
	}
out:
	cs_8409_apple_unlock(apple, locked);
	snd_hda_power_down_pm(codec);
	return changed;
}

static int cs_8409_apple_mic_boost_info(struct snd_kcontrol *kcontrol,
					struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 1;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = 1;
	uinfo->value.integer.step = 1;
	return 0;
}

static int cs_8409_apple_mic_boost_get(struct snd_kcontrol *kcontrol,
				       struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);

	if (!apple)
		return -ENODEV;

	ucontrol->value.integer.value[0] = READ_ONCE(apple->mic_boost);
	return 0;
}

static int cs_8409_apple_mic_boost_put(struct snd_kcontrol *kcontrol,
				       struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_apple_state *apple = cs8409_apple_state(codec);
	unsigned int old_val;
	long val;
	int err, changed = 0;
	bool locked;

	if (!apple)
		return -ENODEV;

	val = clamp_t(long, ucontrol->value.integer.value[0], 0, 1);
	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(apple);
	old_val = apple->mic_boost;
	if (old_val != (unsigned int)val) {
		WRITE_ONCE(apple->mic_boost, (unsigned int)val);
		if (apple->capturing && apple->capturing_headset) {
			err = cs_8409_apple_apply_mic_boost(codec);
			if (err < 0) {
				WRITE_ONCE(apple->mic_boost, old_val);
				changed = err;
				goto out;
			}
		}
		changed = 1;
	}
out:
	cs_8409_apple_unlock(apple, locked);
	snd_hda_power_down_pm(codec);
	return changed;
}

static const struct snd_kcontrol_new cs_8409_apple_mic_vol_ctrl = {
	.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
	.access = SNDRV_CTL_ELEM_ACCESS_READWRITE | SNDRV_CTL_ELEM_ACCESS_TLV_READ,
	.info = cs_8409_apple_mic_vol_info,
	.get = cs_8409_apple_mic_vol_get,
	.put = cs_8409_apple_mic_vol_put,
	.tlv = { .p = cs8409_apple_mic_db_scale },
};

static const struct snd_kcontrol_new cs_8409_apple_mic_sw_ctrl = {
	.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
	.info = snd_ctl_boolean_mono_info,
	.get = cs_8409_apple_mic_sw_get,
	.put = cs_8409_apple_mic_sw_put,
};

static const struct snd_kcontrol_new cs_8409_apple_mic_boost_ctrl = {
	.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
	.access = SNDRV_CTL_ELEM_ACCESS_READWRITE | SNDRV_CTL_ELEM_ACCESS_TLV_READ,
	.info = cs_8409_apple_mic_boost_info,
	.get = cs_8409_apple_mic_boost_get,
	.put = cs_8409_apple_mic_boost_put,
	.tlv = { .p = cs8409_apple_mic_boost_db_scale },
};

int cs8409_apple_probe(struct hda_codec *codec)
{
        const struct cs8409_apple_model *model;
        struct cs8409_spec *spec;
        struct cs8409_apple_state *apple;
        bool locked;
        int err;

        model = cs8409_apple_lookup_model(codec->core.subsystem_id);
        if (!model) {
                switch (codec->fixup_id) {
                case CS8409_APPLE_IMAC:
                        model = &cs8409_apple_imac_model;
                        break;
                case CS8409_APPLE_MBP_SSM:
                        model = &cs8409_apple_mbp_ssm_model;
                        break;
                case CS8409_APPLE_MBP_MAX:
                        model = &cs8409_apple_mbp_max_model;
                        break;
                default:
                        dev_err(hda_codec_dev(codec), "UNKNOWN subsystem id 0x%08x\n",
                                codec->core.subsystem_id);
                        return -ENODEV;
                }
        }

        spec = cs8409_apple_alloc_spec(codec);
        if (!spec)
                return -ENOMEM;
        apple = spec->apple;
        apple->model = model;

        apple->spk_vol[0] = 0x9f;
        apple->spk_vol[1] = 0x9f;
        apple->hp_vol[0] = 63;
        apple->hp_vol[1] = 63;
        apple->mic_vol = 109;
        apple->mic_boost = 1;

        spec->exec_verb = codec->core.exec_verb;
        codec->core.exec_verb = cs8409_cs42l83_exec_verb;

        apple->cs42l83_codec = cs8409_cs42l83_codec_template;
        spec->scodecs[CS8409_CODEC0] = &apple->cs42l83_codec;
        spec->num_scodecs = 1;
        spec->scodecs[CS8409_CODEC0]->codec = codec;
        WRITE_ONCE(spec->scodecs[CS8409_CODEC0]->suspended, 0);
        cs8409_i2c_reset_cache(codec);

#ifndef CS8409_NEW_HDA_OPS
        codec->patch_ops = cs_8409_apple_patch_ops;
#endif

        spec->gen.suppress_auto_mute = 1;
        spec->gen.no_primary_hp = 1;
        spec->gen.suppress_vmaster = 1;

        spec->gpio_dir = spec->scodecs[CS8409_CODEC0]->reset_gpio;
        spec->gpio_data = 0;
        spec->gpio_mask = model->gpio_mask;

        cs8409_fix_caps(codec, CS8409_CS42L83_HP_PIN_NID);
        cs8409_fix_caps(codec, CS8409_CS42L83_HP_MIC_PIN_NID);
        cs8409_fix_caps(codec, model->linein_nid);

        INIT_LIST_HEAD(&apple->unsol_list);
        apple->headset_play_format_setup_needed = 1;
        apple->headset_capture_format_setup_needed = 1;

        err = cs_8409_apple_parse_auto_config(codec);
        if (err < 0)
                goto error;

        spec->gen.pcm_playback_hook = cs_8409_playback_pcm_hook_cleanup_locked;
        spec->gen.pcm_capture_hook = cs_8409_capture_pcm_hook_cleanup_locked;
        spec->gen.automute_hook = cs_8409_automute;

        if (model->has_hw_spk_vol) {
                if (!snd_hda_gen_add_kctl(&spec->gen, "Speaker Playback Volume",
                                          &cs_8409_apple_spk_vol_ctrl) ||
                    !snd_hda_gen_add_kctl(&spec->gen, "Speaker Playback Switch",
                                          &cs_8409_apple_spk_sw_ctrl)) {
                        err = -ENOMEM;
                        goto error;
                }
        }
        if (!snd_hda_gen_add_kctl(&spec->gen, "Headphone Playback Volume",
                                  &cs_8409_apple_hp_vol_ctrl) ||
            !snd_hda_gen_add_kctl(&spec->gen, "Headphone Playback Switch",
                                  &cs_8409_apple_hp_sw_ctrl) ||
            !snd_hda_gen_add_kctl(&spec->gen, "Mic Capture Volume",
                                  &cs_8409_apple_mic_vol_ctrl) ||
            !snd_hda_gen_add_kctl(&spec->gen, "Mic Capture Switch",
                                  &cs_8409_apple_mic_sw_ctrl) ||
            !snd_hda_gen_add_kctl(&spec->gen, "Mic Boost Volume",
                                  &cs_8409_apple_mic_boost_ctrl)) {
                err = -ENOMEM;
                goto error;
        }

        snd_hda_codec_set_name(codec, "CS8409/CS42L83");

        locked = cs_8409_apple_lock(apple);
        err = cs_8409_boot_setup(codec);
        if (err >= 0) {
                cs_8409_apple_save_gpio_state(codec);
                apple->headset_phase = 2;
        }
        cs_8409_apple_unlock_and_report(codec, locked);
        if (err < 0)
                goto error;

        if (register_pm_notifier(&apple->pm_nb) == 0)
                apple->pm_nb_registered = true;

        return 0;

error:
        cs8409_apple_free(codec);
        return err;
}


