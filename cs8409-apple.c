// SPDX-License-Identifier: GPL-2.0-or-later
/* Apple CS8409/CS42L83 HDA core, PCM, mixer controls, jack & PM */

#include <linux/dmi.h>
#include <linux/suspend.h>
#include "cs8409-apple.h"

// this is a list of i2c commands for init
static const struct cs8409_i2c_param cs42l83_init_reg_seq[] = {
};

static struct sub_codec cs8409_cs42l83_codec = {
        .addr = CS42L83_I2C_ADDR,
        .reset_gpio = CS8409_CS42L83_RESET,
        .irq_mask = CS8409_CS42L83_INT,
        .init_seq = cs42l83_init_reg_seq,
        .init_seq_num = ARRAY_SIZE(cs42l83_init_reg_seq),
        .hp_jack_in = 0,
        .mic_jack_in = 0,
        .linein_jack_in = 0,
        .paged = 1,
        .suspended = 1,
        .no_type_dect = 0,
};

// attempt at an explicit setup ie not generic


static bool cs_8409_apple_lock(struct cs8409_spec *spec)
{
	if (WARN_ON_ONCE(READ_ONCE(spec->apple_mutex_owner) == current))
		return false;
	mutex_lock(&spec->apple_mutex);
	WRITE_ONCE(spec->apple_mutex_owner, current);
	return true;
}

static void cs_8409_apple_unlock(struct cs8409_spec *spec, bool locked)
{
	if (!locked)
		return;
	WRITE_ONCE(spec->apple_mutex_owner, NULL);
	mutex_unlock(&spec->apple_mutex);
}

static void cs_8409_apple_unlock_and_report(struct hda_codec *codec, bool locked)
{
	struct cs8409_spec *spec = codec->spec;
	bool report_jack = false;
	bool release_button = false;

	if (!locked)
		return;
	if (spec->jack_report_pending) {
		spec->jack_report_pending = false;
		report_jack = true;
	}
	if (spec->button_release_pending) {
		spec->button_release_pending = false;
		release_button = true;
	}
	WRITE_ONCE(spec->apple_mutex_owner, NULL);
	mutex_unlock(&spec->apple_mutex);

	if (report_jack)
		snd_hda_jack_report_sync(codec);
	if (release_button) {
		snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, 0);
		snd_hda_jack_report_sync(codec);
	}
}

// this is a copy from playback_pcm_prepare in hda_generic.c
// initially I needed to do the Apple setup BEFORE the snd_hda_multi_out_analog_prepare
// in order to overwrite the Apple setup with the actual format/stream id
// NOTA BENE - if playback_pcm_prepare is changed in hda_generic.c then
// those changes must be re-implemented here
// we need this order because snd_hda_multi_out_analog_prepare writes the
// the format and stream id's to the audio nodes
//// so far we have left the Apple setup of the nodes format and stream id's in
// now updated to set the actual format where Apple does the format/stream id setup
// Apples format is very specifically S24_3LE (24 bit), 4 channel, 44.1 kHz
// S24_3LE seems to be very difficult to create so best Ive done is
// S24_LE (24 in 32 bits) or S32_LE
// it seems the digital setup is able to handle this with the Apple TDM
// setup but if we use the normal prepare hook order this overrwites
// the node linux 0x2, 0x3 setup with the Apple setup which leads to noise
// (the HDA specs say the node format setup must match the data)
// if we do the Apple setup and then the snd_hda_multi_out_analog_prepare
// the nodes will have the slightly different but working format
// with proper update of stream format at same point as in Apple log we need to pass
// the actual playback format as passed to this routine to our new "hook"
// cs_8409_pcm_playback_pre_prepare_hook
// to define the cached format correctly in that routine
// so far my analysis is that hinfo stores the stream format in the kernel format style
// but what is passed to cs_8409_playback_pcm_prepare is the format in HDA style
// not yet figured how to convert from kernel format style to HDA style

static int cs_8409_playback_pcm_prepare(struct hda_pcm_stream *hinfo,
                                struct hda_codec *codec,
                                unsigned int stream_tag,
                                unsigned int format,
                                struct snd_pcm_substream *substream)
{
        struct hda_gen_spec *spec = codec->spec;
        int err;
        bool locked;
        codec_dbg(codec, "cs_8409_playback_pcm_prepare\n");

        if (!spec)
                return -ENODEV;

        snd_hda_power_up_pm(codec);
        locked = cs_8409_apple_lock(codec->spec);

        codec_dbg(codec, "cs_8409_playback_pcm_prepare: NID=0x%x, stream=0x%x, format=0x%x\n",
                  hinfo->nid, stream_tag, format);

        cs_8409_pcm_playback_pre_prepare_hook(hinfo, codec, stream_tag, format, substream,
                               HDA_GEN_PCM_ACT_PREPARE);

        // now dont think we need this - we now explicitly copy the 1st 2 channels to 2nd 2 channels
        // if given 2 channel input
        // plus all headset output is also explicitly being done
        // well thats unexpected - if we comment this we loose headphone output
        //err = snd_hda_multi_out_analog_prepare(codec, &spec->multiout,
        //                                       stream_tag, format, substream);
        err = 0;

	// we cant call directly as call_pcm_playback_hook is local to hda_generic.c
        //        call_pcm_playback_hook(hinfo, codec, substream,
        //                               HDA_GEN_PCM_ACT_PREPARE);
	// but its a trivial function - at least for the moment!!
	if (err)
                codec_dbg(codec, "cs_8409_playback_pcm_prepare err %d\n", err);
        if (!err)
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

	if (spec->gen.dyn_adc_switch) {
		if (spec->jack_present && spec->have_mike)
			return 0x1a;
		return spec->intmike_adc_nid;
	}
	return hinfo->nid;
}

// this is a copy from capture_pcm_prepare in hda_generic.c
// NOTA BENE - if capture_pcm_prepare is changed in hda_generic.c then
// those changes must be re-implemented here
static int cs_8409_capture_pcm_prepare(struct hda_pcm_stream *hinfo,
                               struct hda_codec *codec,
                               unsigned int stream_tag,
                               unsigned int format,
                               struct snd_pcm_substream *substream)
{
        struct cs8409_spec *spec = codec->spec;
        bool locked;
        hda_nid_t nid;

        if (!spec)
                return -ENODEV;

        snd_hda_power_up_pm(codec);
        locked = cs_8409_apple_lock(spec);
        nid = cs_8409_get_active_capture_nid(codec, hinfo);

        codec_dbg(codec, "cs_8409_capture_pcm_prepare\n");

        codec_dbg(codec, "cs_8409_capture_pcm_prepare: NID=0x%x (active 0x%x), stream=0x%x, format=0x%x\n",
                  hinfo->nid, nid, stream_tag, format);

        if (spec->gen.dyn_adc_switch) {
                spec->gen.cur_adc = nid;
                spec->gen.cur_adc_stream_tag = stream_tag;
                spec->gen.cur_adc_format = format;
        }

        cs_8409_pcm_capture_pre_prepare_hook(hinfo, codec, stream_tag, format, substream,
                              HDA_GEN_PCM_ACT_PREPARE);

	// we have a problem - this has to handle 2 different types of stream - the internal mike
	// and the external headset mike (cs42l83)


	// NOTE - the following snd_hda_codec_stream no longer do anything
	//        we have already set the stream data in the pre prepare hook
	//        - so as the format here is same (or at least should be!!) as that setup there is no format difference to that
	//        cached and snd_hda_coded_setup_stream does nothing

	if (nid == spec->intmike_adc_nid)
	{

	// so this is getting stranger and stranger
	// the most valid recording is S24_3LE (0x4031) - except that the data we get out is S32_LE (low byte 0)
	// - so it doesnt play right - and it messes with arecords vumeter
	// (S32_LE is officially 0x4041 - but using that format doesnt seem to have valid data - audio very low)
	//// so now try forcing the format here to 0x4031
	//// well that fails miserably - the format mismatch stops data totally
	// it now appears we get the same data with either 0x4031 or 0x4041 - both are low volume
	// - however scaling (normalizing) in audacity we get the right sound with similar quality to OSX
	// so now think the low volume is right - and OSX must be scaling/processing the data in CoreAudio
	// (is the internal mike a fake 24 bits - ie its actually 16 bits but stuffed in the low end of the
	//  24 bits - hence low volume - preliminary scaling attempts in audacity suggest this might be true!!)

        snd_hda_codec_setup_stream(codec, nid, stream_tag, 0, format);

	}
	else if (nid == 0x1a)
	{

	// do we need a pre-prepare function??
	// maybe for this the external mike ie cs42l83 input

        snd_hda_codec_setup_stream(codec, nid, stream_tag, 0, format);

	}
	else
		dev_info(hda_codec_dev(codec), "cs_8409_capture_pcm_prepare - UNIMPLEMENTED input nid 0x%x\n", nid);

	// we cant call directly as call_pcm_capture_hook is local to hda_generic.c
        //call_pcm_capture_hook(hinfo, codec, substream,
        //                      HDA_GEN_PCM_ACT_PREPARE);
	// but its a trivial function - at least for the moment!!
	// note this hook if defined also needs to switch between the 2 versions of input!!
        if (spec->gen.pcm_capture_hook)
                spec->gen.pcm_capture_hook(hinfo, codec, substream, HDA_GEN_PCM_ACT_PREPARE);

        cs_8409_apple_unlock_and_report(codec, locked);
        snd_hda_power_down_pm(codec);

        return 0;
}


// copy of snd_hda_jack_detect_enable_callback code so doesnt send AC_VERB_SET_UNSOLICITED_ENABLE
// for Apple there are no AC_VERB_SET_UNSOLICITED_ENABLE verbs sent for 8409
// it appears unsolicited response is pre-enabled
// but we need to fix this to setup the callback on such responses
// note that the current (>5.13) callback does not have a tag argument

// this is a copy of local routine call_jack_callback from hda_jack.c


static const struct snd_pcm_chmap_elem cs_8409_chmap[] = {
        { .channels = 2,
          .map = { SNDRV_CHMAP_FL, SNDRV_CHMAP_FR } },
        { .channels = 4,
          .map = { SNDRV_CHMAP_FL, SNDRV_CHMAP_FR,
                   SNDRV_CHMAP_RL, SNDRV_CHMAP_RR } },
        { }
};

// renamed this function as we dont want it called on resume
// because we are using an explicit version of build controls we can add it there

static int cs_8409_apple_boot_init(struct hda_codec *codec)
{
	struct hda_pcm *info = NULL;
	struct cs8409_spec *spec = codec->spec;

	// so apparently if we do not define a resume function
	// then this init function will be called on resume
	// is that what we want here??
	// NOTE this is called for either playback or capture

	codec_dbg(codec, "cs_8409_apple_boot_init\n");

	// update the streams specifically by nid
	// we seem to have only 1 stream here with the nid of 0x02
	// (I still dont really understand the linux generic coding here)
	// with capture devices we seem to get 2 pcm streams (0 and 1)
	// each pcm stream has an output stream (0) and an input stream (1)
	// the 1st pcm stream (0) is assigned nid 0x02 for output and nid 0x22 (macbook pro) for input (internal mike)
	// the 2nd pcm stream (1) has a dummy output stream and nid 0x1a for input (headset mike via cs42l83)
	// (NOTE this means the line input stream (0x45->0x23) (macbook pro) is not assigned currently ie not useable)

        list_for_each_entry(info, &codec->pcm_list_head, list) {
                int stream;

                for (stream = 0; stream < 2; stream++) {
                        struct hda_pcm_stream *hinfo = &info->stream[stream];

			if (hinfo != NULL)
			{
				if (stream == SNDRV_PCM_STREAM_PLAYBACK)
				{
					if (hinfo->nid == 0x02)
					{
						codec_dbg(codec, "cs_8409_apple_boot_init info playback stream %d pointer %p\n", stream, hinfo);
						// so now we need to force the rates and formats to the single one Apple defines ie 44.1 kHz and S24_LE
						// probably can leave S32_LE
						// we can still handle 2/4 channel (what about 1 channel?)
						hinfo->rates = SNDRV_PCM_RATE_44100;
						hinfo->formats = SNDRV_PCM_FMTBIT_S32_LE | SNDRV_PCM_FMTBIT_S24_LE;
						codec_dbg(codec, "playback info stream forced nid 0x%02x rates 0x%08x formats 0x%016llx\n", hinfo->nid, hinfo->rates, hinfo->formats);

						// update the playback function
						hinfo->ops.prepare = cs_8409_playback_pcm_prepare;
					}
				}
				else if (stream == SNDRV_PCM_STREAM_CAPTURE)
				{
					if (hinfo->nid == spec->intmike_adc_nid ||
					    hinfo->nid == 0x1a ||
					    (spec->gen.dyn_adc_switch && hinfo->substreams > 0))
					{
						codec_dbg(codec, "cs_8409_apple_boot_init info capture stream %d nid 0x%02x pointer %p\n",
							  stream, hinfo->nid, hinfo);
						hinfo->rates = SNDRV_PCM_RATE_44100;
						/* HDA DMA always uses 32-bit sample containers, so packed
						 * 3-byte S24_3LE cannot be delivered by the controller */
						hinfo->formats = SNDRV_PCM_FMTBIT_S32_LE | SNDRV_PCM_FMTBIT_S24_LE;
						codec_dbg(codec, "capture info stream forced nid 0x%02x rates 0x%08x formats 0x%016llx maxbps %d\n",
							  hinfo->nid, hinfo->rates, hinfo->formats, hinfo->maxbps);
						hinfo->ops.prepare = cs_8409_capture_pcm_prepare;
					}
					// still not sure what we do about the linein nid
					// is this bidirectional - because we have no lineout as far as I can see
				}
			}
			else
				codec_dbg(codec, "cs_8409_apple_boot_init info pcm stream %d NULL\n", stream);
		}
	}


	//list_for_each_entry(kctl, &codec->card->controls, list) {


	codec_dbg(codec, "end cs_8409_apple_boot_init\n");

	return 0;
}


int cs8409_apple_init(struct hda_codec *codec)
{
	//struct snd_kcontrol *kctl = NULL;

	// not sure what the init function is supposed to be doing
	// its called in snd_hda_codec_build_controls
	// but also from the default resume function hda_call_codec_resume

	// so apparently if we do not define a resume function
	// then this init function will be called on resume
	// is that what we want here??
	// NOTE this is called for either playback or capture

	codec_dbg(codec, "cs8409_apple_init\n");


	//	/* init_verb sequence for C0/C1/C2 errata*/
	//} else if (spec->vendor_nid == CS4208_VENDOR_NID) {


	//// so it looks as tho we have an issue when using headsets
	//// - because the 8409 is totally messed up it does not switch the inputs
	//// when a headset is plugged in
	//// not sure about this here - maybe move to where disable internal mike nodes


	// so the following powers on all active nodes - but if we have just plugged
	// in a headset thats still the internal mike and amps

	// commenting this as we dont need it
	// it powers on the nids, plus updates the mute/volume
	// via path_power_update and activate_amp_in or activate_amp_out


	// read UNSOL enable data to see what initial setup is


	//	init_input_coef(codec);
	//	init_digital_coef(codec);


	codec_dbg(codec, "end cs8409_apple_init\n");

	return 0;
}

void cs_8409_cs42l83_mark_jack(struct hda_codec *codec);

static void cs_8409_apple_save_gpio_state(struct hda_codec *codec)
{
        struct cs8409_spec *spec = codec->spec;
        unsigned int gpio_mask, gpio_dir;

        if (!spec)
                return;
        gpio_mask = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_MASK, 0);
        gpio_dir = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DIRECTION, 0);
        if (gpio_mask == 0xffffffff || gpio_dir == 0xffffffff) {
                codec_warn(codec, "cs_8409_apple_save_gpio_state: GPIO verb read failed\n");
                return;
        }
        spec->boot_gpio_mask = gpio_mask;
        spec->boot_gpio_dir = gpio_dir;
        codec_dbg(codec, "cs_8409_apple_save_gpio_state: mask=0x%02x dir=0x%02x\n",
                  gpio_mask, gpio_dir);
}

static bool cs_8409_apple_lost_state(struct hda_codec *codec)
{
        struct cs8409_spec *spec = codec->spec;
        unsigned int gpio_mask, gpio_dir;

        if (!spec)
                return false;
        gpio_mask = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_MASK, 0);
        gpio_dir = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DIRECTION, 0);
        if (gpio_mask == 0xffffffff || gpio_dir == 0xffffffff) {
                codec_warn(codec, "cs_8409_apple_lost_state: GPIO verb read failed\n");
                return false;
        }
        if (!spec->boot_gpio_mask)
                return (gpio_dir & 0x02) == 0 ||
                       (gpio_mask & spec->gpio_mask) != spec->gpio_mask;
        if (gpio_mask == spec->boot_gpio_mask && gpio_dir == spec->boot_gpio_dir)
                return false;
        codec_dbg(codec, "cs_8409_apple_lost_state: mask=0x%02x dir=0x%02x (expected 0x%02x/0x%02x)\n",
                  gpio_mask, gpio_dir, spec->boot_gpio_mask, spec->boot_gpio_dir);
        return true;
}

static void cs_8409_apple_apply_hp_vol(struct hda_codec *codec, int ch);

void cs_8409_apple_mute_hp(struct hda_codec *codec)
{
        cs42l83_i2c_write(codec, 0x2301, 0x3f);
        cs42l83_i2c_write(codec, 0x2303, 0x3f);
        cs42l83_headset_enable_off(codec);
        cs42l83_power_off_codec_output(codec);
}

void cs_8409_apple_unmute_hp(struct hda_codec *codec)
{
        cs42l83_set_power_state_on(codec, 0);
        cs_8409_apple_apply_hp_vol(codec, 0);
        cs_8409_apple_apply_hp_vol(codec, 1);
        cs42l83_headset_enable_on(codec);
}

static void cs_8409_apple_resume_jack_work(struct work_struct *work)
{
	struct cs8409_spec *spec = container_of(work, struct cs8409_spec, resume_jack_work);
	struct hda_codec *codec = spec->codec;
	bool locked;

	if (!codec)
		return;

	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(spec);
	cs_8409_apple_reconcile_jack(codec);
	cs_8409_apple_unlock_and_report(codec, locked);
	snd_hda_power_down_pm(codec);
}

static int cs_8409_apple_pm_notify(struct notifier_block *nb,
				   unsigned long action, void *data)
{
	struct cs8409_spec *spec = container_of(nb, struct cs8409_spec, pm_nb);

	if (action == PM_POST_SUSPEND || action == PM_POST_HIBERNATION)
		queue_work(system_wq, &spec->resume_jack_work);
	return NOTIFY_DONE;
}

int cs8409_apple_resume(struct hda_codec *codec)
{
        struct cs8409_spec *spec = codec->spec;
        bool locked;

        if (!spec)
                return 0;

        codec_dbg(codec, "cs8409_apple_resume\n");

#ifdef CS8409_NEW_HDA_OPS
        cs8409_apple_init(codec);
#else
	// code copied from default resume patch ops
	if (codec->patch_ops.init)
		codec->patch_ops.init(codec);
#endif

        locked = cs_8409_apple_lock(spec);
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_POWER_STATE, AC_PWRST_D0);
        snd_hda_regmap_sync(codec);
        if (spec->num_scodecs > 0 && spec->scodecs[CS8409_CODEC0])
                spec->scodecs[CS8409_CODEC0]->suspended = 0;
        cs8409_i2c_reset_cache(codec);

        if (cs_8409_apple_lost_state(codec)) {
                spec->button_release_pending = false;
                snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, 0);
                cs_8409_set_headset_input_src(codec, false);
                spec->headset_phase = 0;
                spec->jack_present = 0;
                spec->have_mike = 0;
                spec->have_buttons = 0;
                spec->headset_play_format_setup_needed = 1;
                spec->headset_capture_format_setup_needed = 1;
                spec->headset_presetup_done = 0;
                spec->play_init = 0;
                spec->capture_init = 0;
                spec->play_init_count = 0;
                spec->capture_init_count = 0;
                spec->playing = 0;
                spec->capturing = 0;
                spec->capturing_headset = 0;
                spec->block_unsol = 0;

                if (cs_8409_boot_setup(codec) == 0)
                        cs_8409_apple_save_gpio_state(codec);
                else
                        codec_err(codec, "cs8409_apple_resume: boot setup failed\n");

                spec->block_unsol = 0;
                spec->headset_phase = 2;

                cs_8409_cs42l83_mark_jack(codec);
                spec->jack_report_pending = true;
        } else {
                snd_hda_codec_write(codec, codec->core.afg, 0,
                                    AC_VERB_SET_GPIO_UNSOLICITED_RSP_MASK,
                                    CS8409_CS42L83_INT);
                if (cs_8409_apple_jack_changed(codec)) {
                        queue_work(system_wq, &spec->resume_jack_work);
                } else if (spec->jack_present && spec->playing &&
                           spec->headset_play_format_setup_needed == 0) {
                        cs_8409_apple_unmute_hp(codec);
                }
        }
        cs_8409_apple_unlock_and_report(codec, locked);

        codec_dbg(codec, "end cs8409_apple_resume\n");
        return 0;
}

int cs8409_apple_suspend(struct hda_codec *codec)
{
        struct cs8409_spec *spec = codec->spec;
        bool locked;

        codec_dbg(codec, "cs8409_apple_suspend\n");
        if (!spec)
                return 0;
        locked = cs_8409_apple_lock(spec);
        snd_hda_codec_write(codec, codec->core.afg, 0,
                            AC_VERB_SET_GPIO_UNSOLICITED_RSP_MASK, 0);
        if (spec->jack_present)
                cs_8409_apple_mute_hp(codec);
        if (spec->num_scodecs > 0 && spec->scodecs[CS8409_CODEC0])
                spec->scodecs[CS8409_CODEC0]->suspended = 1;
        cancel_delayed_work_sync(&spec->i2c_clk_work);
        cs8409_disable_i2c_clock(codec);
        cs_8409_apple_unlock(spec, locked);
        return 0;
}

int cs8409_apple_check_power_status(struct hda_codec *codec, hda_nid_t nid)
{
        codec_dbg(codec, "cs8409_apple_check_power_status\n");
        // no additional code for this so just dummy it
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


	// try here - its mainly dumping the pcms which have been built by now
	cs_8409_apple_boot_init(codec);

	// so if we have paths (active??) then snd_hda_gen_build_controls will add the end point
	// (ie adc input nid or output nid (often dac but just pass through for 8409) as jacks
	// if the nid has no PIN_SENSE then these will be phantom jacks (which means treated as always plugged in)

	snd_hda_jack_add_kctl(codec, CS8409_CS42L83_HP_PIN_NID, "Headphone", false,
			      SND_JACK_HEADPHONE, cs_8409_headset_keymap);

	err = snd_hda_gen_build_controls(codec);
	if (err < 0)
		return err;
	snd_hda_apply_fixup(codec, HDA_FIXUP_ACT_BUILD);

	// this seems better as snd_hda_gen_build_controls does an hda_exec_init_verbs call
	// before calling the init patch_ops function
	// - on the other hand currently it is just dumping data doesnt actually do anything


	// before or after the snd_hda_apply_fixup??

	codec_dbg(codec, "end cs8409_apple_build_controls\n");
	return 0;
}

int cs8409_apple_build_pcms(struct hda_codec *codec)
{
	int retval;
        struct hda_pcm *pcm;
	//struct cs8409_spec *spec = codec->spec;
	//struct hda_pcm *info = NULL;
	//struct hda_pcm_stream *hinfo = NULL;


        codec_dbg(codec, "cs8409_apple_build_pcms\n");


        // so I dont get how this leads to the observed controls in pulse/alsa
        // so far snd_hda_gen_build_pcms seems to add channel maps of stereo and 2.1
        // - cant figure out where the surround is generated from
        // (also cant see any way to disable the 2.1 without explicit recoding)


        // to replace this with explicit code would require a lot of static function copying
        // from hda_generic.c (and maybe hda_codec.c)
        // current issue is the default code will add a 2.1 chmap for 4 channels - I want to remove that
	retval =  snd_hda_gen_build_pcms(codec);


        list_for_each_entry(pcm, &codec->pcm_list_head, list) {
                //const struct snd_pcm_chmap_elem *elem;
		if (pcm != NULL) {
			codec_dbg(codec, "cs8409_apple_build_pcms name %s\n", pcm->name);
			if (pcm->stream[SNDRV_PCM_STREAM_PLAYBACK].channels_max == 4) {
				codec_dbg(codec, "cs8409_apple_build_pcms - adding chmap OK\n");
				pcm->stream[SNDRV_PCM_STREAM_PLAYBACK].chmap = cs_8409_chmap;
			}
		}
	}

	// we still dont have the pcm streams defined by here
	// ah this is all done in snd_hda_codec_build_pcms
	// which calls this patch routine or snd_hda_gen_build_pcms
	// but the query supported pcms is only done after this
        codec_dbg(codec, "end cs8409_apple_build_pcms\n");
	return retval;
}


// copy of cs8409_fix_caps with debug prints
// - rather than adding the prints to the patch_cs8409.c routine
static void cs8409_fix_caps_debug(struct hda_codec *codec, unsigned int nid)
{
	int caps;

	/* CS8409 is simple HDA bridge and intended to be used with a remote
	 * companion codec. Most of input/output PIN(s) have only basic
	 * capabilities. Receive and Transmit NID(s) have only OUTC and INC
	 * capabilities and no presence detect capable (PDC) and call to
	 * snd_hda_gen_build_controls() will mark them as non detectable
	 * phantom jacks. However, a companion codec may be
	 * connected to these pins which supports jack detect
	 * capabilities. We have to override pin capabilities,
	 * otherwise they will not be created as input devices.
	 */
	caps = snd_hdac_read_parm(&codec->core, nid, AC_PAR_PIN_CAP);
	if (caps >= 0)
		snd_hdac_override_parm(&codec->core, nid, AC_PAR_PIN_CAP,
				       (caps | (AC_PINCAP_IMP_SENSE | AC_PINCAP_PRES_DETECT)));

	codec_dbg(codec, "cs8409_fix_caps nid 0x%02x pcap  0x%08x :  0x%08x 0x%08x 0x%08x\n",nid,caps,AC_PINCAP_IMP_SENSE,AC_PINCAP_PRES_DETECT,AC_PINCAP_IMP_SENSE | AC_PINCAP_PRES_DETECT);
	codec_dbg(codec, "cs8409_fix_caps nid 0x%02x wcap  0x%08x :  0x%08x\n",nid,get_wcaps(codec, nid),AC_WCAP_UNSOL_CAP);

	snd_hda_override_wcaps(codec, nid, (get_wcaps(codec, nid) | AC_WCAP_UNSOL_CAP));
}


// set up some local routines we can call in our main code to call the hda functions we need

void cs_8409_cs42l83_mark_jack(struct hda_codec *codec)
{
        struct hda_jack_tbl *event;

        codec_dbg(codec, "cs_8409_cs42l83_mark_jack\n");

        // this is how the Dell fixups do it
        // first explicitly get the jacktbl entry using the known jack nids
        // so can create the res data tag to pass to the standard snd_hda_jack_unsol_event
        // (minus actual GPIO etc data usually seen in the res)
        // - which then scans the jacktbl for the tag etc
        // but primarily marks the jack as dirty prior to snd_hda_jack_report_sync call
        // plus calls the jack callbacks

        event = snd_hda_jack_tbl_get_mst(codec, CS8409_CS42L83_HP_PIN_NID, 0);

        if (event) {
                event->jack_dirty = 1;
        }

        event = snd_hda_jack_tbl_get_mst(codec, CS8409_CS42L83_HP_MIC_PIN_NID, 0);
        if (event) {
                event->jack_dirty = 1;
        }

        // note that the Dell fixups do calls to snd_hda_jack_unsol_event for each jack nid
        // so we have multiple calls to snd_hda_jack_report_sync
        // so far looks as though this is OK as eventually snd_hda_jack_report_sync calls snd_kctl_jack_report
        // to update user side which first checks if stored data is same as updated data and if so does nothing

        codec_dbg(codec, "end cs_8409_cs42l83_mark_jack\n");
}


void cs_8409_cs42l83_jack_report_sync(struct hda_codec *codec)
{
        struct cs8409_spec *spec = codec->spec;

        codec_dbg(codec, "cs_8409_cs42l83_jack_report_sync\n");
        if (spec && READ_ONCE(spec->apple_mutex_owner) == current) {
                spec->jack_report_pending = true;
                return;
        }
        snd_hda_jack_report_sync(codec);
}


// this function is for updating jacks when headphone is plugged in or unplugged


static void cs_8409_cs42l83_unsol_event_handler(struct hda_codec *codec, unsigned int unsol_res);

// so I think this is what gets called for any unsolicited event - including jack plug events
// so anything we do to switch amp/headphone should be done from here

static void cs_8409_cs42l83_jack_unsol_event_locked(struct hda_codec *codec, unsigned int res);

void cs8409_apple_unsol_event(struct hda_codec *codec, unsigned int res)
{
        struct cs8409_spec *spec = codec->spec;
        bool locked;

        if (!spec)
                return;

        snd_hda_power_up_pm(codec);
        locked = cs_8409_apple_lock(spec);
        cs_8409_cs42l83_jack_unsol_event_locked(codec, res);
        cs_8409_apple_unlock_and_report(codec, locked);
        snd_hda_power_down_pm(codec);
}

static void cs_8409_cs42l83_jack_unsol_event_locked(struct hda_codec *codec, unsigned int res)
{
        int tag = (res & AC_UNSOL_RES_TAG) >> AC_UNSOL_RES_TAG_SHIFT;

	// so we have confirmed that these unsol responses are not in linux kernel interrupt state

        //// read UNSOL enable data to see what current setup is

        // so it seems the low order byte of the res for the 8409 is a copy of the GPIO register state
        //// - except that we dont seem to pass this to the callback functions!! - well that was for linux kernel version 4

        codec_dbg(codec, "cs8409_apple_unsol_event UNSOL 0x%08x tag 0x%02x\n",res,tag);


        // so now think we dont follow snd_hda_jack_unsol_event - that assumes multiple jacks (nids) from which we have
        // to find one from the tag - hence the use of the jacbktbl.used count for the tag
        // for Apple we have one tag because we have one jack and multiple nids
        // hda_generic implements a gated jack which maybe for handling the case of
        // 2 nids per jack (one for headphones and one for head mike)
        // (see path_realtek.c which seems to use that for hp nids with mic nids)
        // for the apple case even more problematic as we have more than 2 nids, one for headphone output, one for
        // headset input and one for linein input (currently have no idea how to handle lineout) all in same jack

        // so far it appears Apple enables speakers and disables intmike and linein with no headphone
        // intmike only enabled if perform capture
        // dont have any linein enable examples

        // now updating as per the Dell module - which looks up each jacktbl entry explicitly
        // not sure where to assign the jacktbl/event
        // standard snd_hda_jack_unsol_event does the lookup by tag here
        // Dell does it in the interrupt handler for the subcodec by reading/writing to the subcodec
        // it now seems we have only one jack nid to worry about so could find it here
        // currently going with doing it in cs_8409_cs42l83_mark_jack which we will call
        // from the appropriate place as called by the cs_8409_cs42l83_unsol_event_handler call chain


        // this likely was for kernel version 4 - all kernel 5 versions seem to pass res to call_jack_callback
        //// its the callback struct thats passed as an argument to the callback function
        //// so stuff the res data in the private_data member which seems to be used for such a purpose

        // leave this as is even tho so far have only 1 tag so not really needed
        // so could just call the callback routine directly here
        // now removing this - the main callbacks are power up, power down and mic_autoswitch
        // at the moment we are ignoring any power up/down calls - everything is permanently powered on
        // we still have to deal with mic_autoswitch
        // we could do this in the new cs_8409_cs42l83_mark_jack function


        cs_8409_cs42l83_unsol_event_handler(codec, res);

        // this is the code that generates the AC_VERB_GET_PIN_SENSE (0xf09) verb
        // however if we define the jack as a phantom_jack we do not send the AC_VERB_GET_PIN_SENSE (0xf09) verb

        // NOTA BENE - this is a very significant routine which notifies user space of the
        // jack plug/unplug event
        // however now think we need to move the actual call to when we know we have a jack
        // (as per the Dell code to after the cs42l83 headphone sense)
}

// Im pretty convinced that Apple uses a timed event from the plugin event
// before performing further setup
// not clear how to set this up in linux
// timer might be way to go but there are some limitations on the timer function
// which is not clear is going to work here
// now think just using msleeps is the way to go - this is similar to code in patch_realtek.c
// for dealing with similar issues

//static void cs_8409_hp_timer_callback(struct timer_list *tlist)

// have an explict one for 8409
// cs_free is just a definition
//#define cs8409_apple_free		snd_hda_gen_free

static int cs8409_cs42l83_exec_verb(struct hdac_device *dev, unsigned int cmd, unsigned int flags,
                                    unsigned int *res);

void cs8409_apple_free(struct hda_codec *codec)
{
        struct cs8409_spec *spec = codec->spec;

        if (spec) {
                /* Restore original exec_verb before freeing spec to avoid UAF */
                if (spec->exec_verb && codec->core.exec_verb == cs8409_cs42l83_exec_verb)
                        codec->core.exec_verb = spec->exec_verb;
                if (spec->num_scodecs > 0 && spec->scodecs[CS8409_CODEC0])
                        spec->scodecs[CS8409_CODEC0]->codec = NULL;

                if (spec->pm_nb_registered) {
                        unregister_pm_notifier(&spec->pm_nb);
                        spec->pm_nb_registered = false;
                }
                cancel_work_sync(&spec->resume_jack_work);

                /* Cancel i2c clock disable timer, and disable clock if left enabled */
                cancel_delayed_work_sync(&spec->i2c_clk_work);
                cs8409_disable_i2c_clock(codec);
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


//      jack handling analysis
//      now it appears that unsolicited events are assumed to be due to jack plug/unplug events
//      so the .unsol_event function is the primary handling function for this
//      and this does NOT appear to depend on PIN_SENSE capability
//      the PIN_SENSE capability seems to be ONLY needed for automute functionality
//      this includes enabling/disabling whether we see a Headphone entry in the settings sound dialog




static int cs_8409_apple_parse_auto_config(struct hda_codec *codec)
{
	struct cs8409_spec *spec = codec->spec;
	int err;
	int i;

        codec_dbg(codec, "cs_8409_apple_parse_auto_config\n");

	err = snd_hda_parse_pin_defcfg(codec, &spec->gen.autocfg, NULL, 0);
	if (err < 0)
		return err;

	err = snd_hda_gen_parse_auto_config(codec, &spec->gen.autocfg);
	if (err < 0)
		return err;

	// note that create_input_ctls is called towards the end of snd_hda_gen_parse_auto_config

	// it appears the auto config assumes that inputs are connected to ADCs
	// (not true for outputs)

	// according to the Dell version the issue is the 8409 nids have no pin sense capabilities
	// and they get set to phantom jacks - the Dell version fixes the 8409 inputs/outputs connected to the cs42l42 companion codec
	// with PIN SENSE and DETECT capabilities (cs8409_fix_caps) then uses the cs8409_cs42l42_exec_verb replacement
	// for the primary spec->exec_verb function to update the returns from the AC_VERB_GET_PIN_SENSE verb for those
	// nids with actual state from the companion codec
	// note this has no bearing on the auto config - its for handling the unsol events properly


        // so do I keep this or not??
	/* keep the ADCs powered up when it's dynamically switchable */
	if (spec->gen.dyn_adc_switch) {
		unsigned int done = 0;
		for (i = 0; i < spec->gen.input_mux.num_items; i++) {
			int idx = spec->gen.dyn_adc_idx[i];
			if (done & (1 << idx))
				continue;
			snd_hda_gen_fix_pin_power(codec,
						  spec->gen.adc_nids[idx]);
			done |= 1 << idx;
		}
	}

	codec_dbg(codec, "end cs_8409_apple_parse_auto_config\n");

	return 0;
}

/* do I need this for 8409 - I certainly need some gpio patching */


// this is from a previous 8409 fixup - remove when see what need to be replaced by


// as per Apple we need to fix the pin config for the linein nid (it defaults as no conn, Line Out which messes the auto config)
// (assuming this swaps as nid swaps for macbook pro/imac)
// except define device as line in not mic in as per Apple, remove the 0x00000100 which is apparently AC_DEFCFG_MISC_NO_PRESENCE
// plus make it a jack like the other jack inputs (so 0x00800001 not 0x90a00101 as per Apple)

static const struct hda_pintbl macbook_pro_pincfgs[] = {
        { 0x45, 0x00800101 },
        { }
};
static const struct hda_pintbl imac_pincfgs[] = {
        { 0x44, 0x00800101 },
        { }
};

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


static void cs_8409_cs42l83_unsol_event_handler(struct hda_codec *codec, unsigned int unsol_res)
{

	codec_dbg(codec, "cs_8409_cs42l83_unsol_event_handler\n");


	// print the stored unsol res which seems to be the GPIO pins state
	codec_dbg(codec, "cs_8409_cs42l83_unsol_event_handler - event unsol_res 0x%08x\n",unsol_res);

	cs_8409_cs42l83_unsolicited_response(codec, unsol_res);


	// now think timers not the way to go
	// patch_realtek.c has to deal with similar issues of plugin, headset detection
	// and just uses msleep calls

        // the delayed_work feature might be a way to go tho

        codec_dbg(codec, "cs_8409_cs42l83_unsol_event_handler end\n");
}


// we have 4 automute hooks
// void (*automute_hook)(struct hda_codec *codec);
// void (*hp_automute_hook)(struct hda_codec *codec, struct hda_jack_callback *cb);
// void (*line_automute_hook)(struct hda_codec *codec, struct hda_jack_callback *cb);
// void (*mic_autoswitch_hook)(struct hda_codec *codec, struct hda_jack_callback *cb);

static void cs_8409_automute(struct hda_codec *codec)
{
	dev_dbg(hda_codec_dev(codec), "cs_8409_automute called\n");
}


static void cs_8409_playback_pcm_hook_cleanup_locked(struct hda_pcm_stream *hinfo,
                                struct hda_codec *codec, struct snd_pcm_substream *substream, int action)
{
        bool locked = false;
        bool pm_up = false;

        if ((action == HDA_GEN_PCM_ACT_OPEN || action == HDA_GEN_PCM_ACT_CLEANUP) &&
            codec && codec->spec) {
                snd_hda_power_up_pm(codec);
                pm_up = true;
                locked = cs_8409_apple_lock(codec->spec);
        }
        cs_8409_playback_pcm_hook(hinfo, codec, substream, action);
        if (codec && codec->spec)
                cs_8409_apple_unlock_and_report(codec, locked);
        if (pm_up)
                snd_hda_power_down_pm(codec);
}

static void cs_8409_capture_pcm_hook_cleanup_locked(struct hda_pcm_stream *hinfo,
                                struct hda_codec *codec, struct snd_pcm_substream *substream, int action)
{
        bool locked = false;
        bool pm_up = false;

        if ((action == HDA_GEN_PCM_ACT_OPEN || action == HDA_GEN_PCM_ACT_CLEANUP) &&
            codec && codec->spec) {
                snd_hda_power_up_pm(codec);
                pm_up = true;
                locked = cs_8409_apple_lock(codec->spec);
        }
        cs_8409_capture_pcm_hook(hinfo, codec, substream, action);
        if (codec && codec->spec)
                cs_8409_apple_unlock_and_report(codec, locked);
        if (pm_up)
                snd_hda_power_down_pm(codec);
}

// new attempt if we decide to use the existing fixup mechanism to handle setup


// for Apple we need multiple versions because so far macbook pro and imacs use different nids


static int cs8409_cs42l83_exec_verb(struct hdac_device *dev, unsigned int cmd, unsigned int flags,
                                    unsigned int *res)
{
        struct hda_codec *codec = container_of(dev, struct hda_codec, core);
        struct cs8409_spec *spec = codec->spec;
        unsigned int nid = ((cmd >> 20) & 0x07f);
        unsigned int verb = ((cmd >> 8) & 0x0fff);

        if (!spec)
                return -ENODEV;

        if (verb == AC_VERB_GET_PIN_SENSE) {
                if (nid == CS8409_CS42L83_HP_PIN_NID ||
                    (spec->linein_nid && nid == spec->linein_nid)) {
                        int present = READ_ONCE(spec->jack_present);

                        codec_dbg(codec, "cs 8409 exec verb pin sense 0x%04x %d\n", nid, present);
                        if (res)
                                *res = present ? AC_PINSENSE_PRESENCE : 0;
                        return 0;
                } else if (nid == CS8409_CS42L83_HP_MIC_PIN_NID) {
                        int present = READ_ONCE(spec->jack_present) && READ_ONCE(spec->have_mike);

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

	spec = kzalloc(sizeof(*spec), GFP_KERNEL);
	if (!spec)
		return NULL;
	codec->spec = spec;
	spec->codec = codec;

	// this allows power control per nid - for Apple ignoring all power control for now
	// this removes eg power up/down on jack plugin/unplug
	// looks like we need an explicit set - 1 maybe default
	codec->power_save_node = 0;
	mutex_init(&spec->apple_mutex);
	spec->apple_mutex_owner = NULL;
        mutex_init(&spec->i2c_mux);
        INIT_DELAYED_WORK(&spec->i2c_clk_work, cs8409_disable_i2c_clock_worker);
        INIT_WORK(&spec->resume_jack_work, cs_8409_apple_resume_jack_work);
        spec->pm_nb.notifier_call = cs_8409_apple_pm_notify;
	snd_hda_gen_spec_init(&spec->gen);

	return spec;
}


static const DECLARE_TLV_DB_SCALE(cs8409_apple_spk_db_scale, -10350, 50, 1);
static const DECLARE_TLV_DB_SCALE(cs8409_apple_hp_db_scale, -6300, 100, 1);
static const DECLARE_TLV_DB_SCALE(cs8409_apple_mic_db_scale, -9700, 100, 1);
static const DECLARE_TLV_DB_SCALE(cs8409_apple_mic_boost_db_scale, 0, 2000, 0);

static void cs_8409_apple_apply_spk_vol(struct hda_codec *codec, int ch)
{
	struct cs8409_spec *spec = codec->spec;
	unsigned int val = spec->spk_mute[ch] ? 0x00 : spec->spk_vol[ch];

	if (ch == 0) {
		cs8409_i2c_write_unpaged(codec, 0xd8, 0x0004, val);
		cs8409_i2c_write_unpaged(codec, 0xda, 0x0004, val);
	} else {
		cs8409_i2c_write_unpaged(codec, 0xdc, 0x0004, val);
		cs8409_i2c_write_unpaged(codec, 0xde, 0x0004, val);
	}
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
	struct cs8409_spec *spec = codec->spec;

	if (!spec)
		return -ENODEV;

	ucontrol->value.integer.value[0] = READ_ONCE(spec->spk_vol[0]);
	ucontrol->value.integer.value[1] = READ_ONCE(spec->spk_vol[1]);
	return 0;
}

static int cs_8409_apple_spk_vol_put(struct snd_kcontrol *kcontrol,
				     struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_spec *spec = codec->spec;
	int ch, changed = 0;
	bool locked;

	if (!spec)
		return -ENODEV;

	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(spec);
	for (ch = 0; ch < 2; ch++) {
		long val = clamp_t(long, ucontrol->value.integer.value[ch], 0, 0xcf);

		if (spec->spk_vol[ch] != (unsigned int)val) {
			spec->spk_vol[ch] = (unsigned int)val;
			changed = 1;
			if (spec->playing && !spec->jack_present)
				cs_8409_apple_apply_spk_vol(codec, ch);
		}
	}
	cs_8409_apple_unlock(spec, locked);
	snd_hda_power_down_pm(codec);
	return changed;
}

static int cs_8409_apple_spk_sw_get(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_spec *spec = codec->spec;

	if (!spec)
		return -ENODEV;

	ucontrol->value.integer.value[0] = !READ_ONCE(spec->spk_mute[0]);
	ucontrol->value.integer.value[1] = !READ_ONCE(spec->spk_mute[1]);
	return 0;
}

static int cs_8409_apple_spk_sw_put(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_spec *spec = codec->spec;
	int ch, changed = 0;
	bool locked;

	if (!spec)
		return -ENODEV;

	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(spec);
	for (ch = 0; ch < 2; ch++) {
		unsigned int mute = !ucontrol->value.integer.value[ch];

		if (spec->spk_mute[ch] != mute) {
			spec->spk_mute[ch] = mute;
			changed = 1;
			if (spec->playing && !spec->jack_present)
				cs_8409_apple_apply_spk_vol(codec, ch);
		}
	}
	cs_8409_apple_unlock(spec, locked);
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

static void cs_8409_apple_apply_hp_vol(struct hda_codec *codec, int ch)
{
	struct cs8409_spec *spec = codec->spec;
	unsigned int reg = (ch == 0) ? 0x2301 : 0x2303;
	unsigned int val = (spec->hp_mute[ch] || spec->hp_vol[ch] == 0) ?
			   0x3f : (63 - spec->hp_vol[ch]);

	cs42l83_i2c_write(codec, reg, val);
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
	struct cs8409_spec *spec = codec->spec;

	if (!spec)
		return -ENODEV;

	ucontrol->value.integer.value[0] = READ_ONCE(spec->hp_vol[0]);
	ucontrol->value.integer.value[1] = READ_ONCE(spec->hp_vol[1]);
	return 0;
}

static int cs_8409_apple_hp_vol_put(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_spec *spec = codec->spec;
	int ch, changed = 0;
	bool locked;

	if (!spec)
		return -ENODEV;

	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(spec);
	for (ch = 0; ch < 2; ch++) {
		long val = clamp_t(long, ucontrol->value.integer.value[ch], 0, 63);

		if (spec->hp_vol[ch] != (unsigned int)val) {
			spec->hp_vol[ch] = (unsigned int)val;
			changed = 1;
			if (spec->playing && spec->jack_present)
				cs_8409_apple_apply_hp_vol(codec, ch);
		}
	}
	cs_8409_apple_unlock(spec, locked);
	snd_hda_power_down_pm(codec);
	return changed;
}

static int cs_8409_apple_hp_sw_get(struct snd_kcontrol *kcontrol,
				   struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_spec *spec = codec->spec;

	if (!spec)
		return -ENODEV;

	ucontrol->value.integer.value[0] = !READ_ONCE(spec->hp_mute[0]);
	ucontrol->value.integer.value[1] = !READ_ONCE(spec->hp_mute[1]);
	return 0;
}

static int cs_8409_apple_hp_sw_put(struct snd_kcontrol *kcontrol,
				   struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_spec *spec = codec->spec;
	int ch, changed = 0;
	bool locked;

	if (!spec)
		return -ENODEV;

	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(spec);
	for (ch = 0; ch < 2; ch++) {
		unsigned int mute = !ucontrol->value.integer.value[ch];

		if (spec->hp_mute[ch] != mute) {
			spec->hp_mute[ch] = mute;
			changed = 1;
			if (spec->playing && spec->jack_present)
				cs_8409_apple_apply_hp_vol(codec, ch);
		}
	}
	cs_8409_apple_unlock(spec, locked);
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

static void cs_8409_apple_apply_mic_vol(struct hda_codec *codec)
{
	struct cs8409_spec *spec = codec->spec;
	unsigned int val = (spec->mic_mute || spec->mic_vol == 0) ?
			   0x9f : ((unsigned int)(s8)((int)spec->mic_vol - 97) & 0xff);

	cs42l83_i2c_write(codec, 0x1d03, val);
}

static void cs_8409_apple_apply_mic_boost(struct hda_codec *codec)
{
	struct cs8409_spec *spec = codec->spec;

	cs42l83_i2c_update_bits(codec, 0x1d01, 0x01,
				spec->mic_boost ? 0x01 : 0x00);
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
	struct cs8409_spec *spec = codec->spec;

	if (!spec)
		return -ENODEV;

	ucontrol->value.integer.value[0] = READ_ONCE(spec->mic_vol);
	return 0;
}

static int cs_8409_apple_mic_vol_put(struct snd_kcontrol *kcontrol,
				     struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_spec *spec = codec->spec;
	long val;
	int changed = 0;
	bool locked;

	if (!spec)
		return -ENODEV;

	val = clamp_t(long, ucontrol->value.integer.value[0], 0, 109);
	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(spec);
	if (spec->mic_vol != (unsigned int)val) {
		spec->mic_vol = (unsigned int)val;
		changed = 1;
		if (spec->capturing && spec->capturing_headset)
			cs_8409_apple_apply_mic_vol(codec);
	}
	cs_8409_apple_unlock(spec, locked);
	snd_hda_power_down_pm(codec);
	return changed;
}

static int cs_8409_apple_mic_sw_get(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_spec *spec = codec->spec;

	if (!spec)
		return -ENODEV;

	ucontrol->value.integer.value[0] = !READ_ONCE(spec->mic_mute);
	return 0;
}

static int cs_8409_apple_mic_sw_put(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_spec *spec = codec->spec;
	unsigned int mute;
	int changed = 0;
	bool locked;

	if (!spec)
		return -ENODEV;

	mute = !ucontrol->value.integer.value[0];
	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(spec);
	if (spec->mic_mute != mute) {
		spec->mic_mute = mute;
		changed = 1;
		if (spec->capturing && spec->capturing_headset)
			cs_8409_apple_apply_mic_vol(codec);
	}
	cs_8409_apple_unlock(spec, locked);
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
	struct cs8409_spec *spec = codec->spec;

	if (!spec)
		return -ENODEV;

	ucontrol->value.integer.value[0] = READ_ONCE(spec->mic_boost);
	return 0;
}

static int cs_8409_apple_mic_boost_put(struct snd_kcontrol *kcontrol,
				       struct snd_ctl_elem_value *ucontrol)
{
	struct hda_codec *codec = snd_kcontrol_chip(kcontrol);
	struct cs8409_spec *spec = codec->spec;
	long val;
	int changed = 0;
	bool locked;

	if (!spec)
		return -ENODEV;

	val = clamp_t(long, ucontrol->value.integer.value[0], 0, 1);
	snd_hda_power_up_pm(codec);
	locked = cs_8409_apple_lock(spec);
	if (spec->mic_boost != (unsigned int)val) {
		spec->mic_boost = (unsigned int)val;
		changed = 1;
		if (spec->capturing && spec->capturing_headset)
			cs_8409_apple_apply_mic_boost(codec);
	}
	cs_8409_apple_unlock(spec, locked);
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
        struct cs8409_spec *spec;
        int err;
        int itm;
        //hda_nid_t *dac_nids_ptr = NULL;
        int fixup_found = 0;

        int explicit = 0;

        //struct hda_pcm *info = NULL;
        //struct hda_pcm_stream *hinfo = NULL;

        codec_dbg(codec, "Patching for CS8409 Apple - explicit %d\n", explicit);


        spec = cs8409_apple_alloc_spec(codec);
        if (!spec)
                return -ENOMEM;


        spec->vendor_nid = CS8409_VENDOR_NID;

        spec->beep_nid = CS8409_BEEP_NID;


        spec->spk_vol[0] = 0x9f;
        spec->spk_vol[1] = 0x9f;
        spec->spk_mute[0] = 0;
        spec->spk_mute[1] = 0;
        spec->hp_vol[0] = 63;
        spec->hp_vol[1] = 63;
        spec->hp_mute[0] = 0;
        spec->hp_mute[1] = 0;
        spec->mic_vol = 109;
        spec->mic_mute = 0;
        spec->mic_boost = 1;


        // so it appears we need to explicitly apply pre probe fixups here
        // note that if the pinconfigs lists are empty the pin config fixup
        // is effectively ignored


        //                 codec->bus->pci->subsystem_vendor,


        // check if we have an implementation for the current machine
        // probably should update the fixup tables and use those
        // for the moment just replicate the ifs being used
        // at the moment seem to get some crash if dont have a known subsystem id
        fixup_found = 0;
        if (codec->core.subsystem_id == 0x106b3900) {
                // macbook pro 14,3
                fixup_found = 1;
        }
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {
                // macbook pro 14,1?13,1, 14,2
                fixup_found = 1;
        }
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {
                // imac 18,3, 19,1, 18,2, 18,1
                fixup_found = 1;
        }

        if (!fixup_found) {
		dev_err(hda_codec_dev(codec), "UNKNOWN subsystem id 0x%08x\n", codec->core.subsystem_id);
                err = -ENODEV;
                goto error;
        }


        // the following coding is the HDA_FIXUP_ACT_PRE_PROBE phase


	//issue init verbs here

        // now going with the Dell way of handling PIN_SENSE for jack plug/unplug events so need this

        codec_dbg(codec, "exec verb setup START\n");
        spec->exec_verb = codec->core.exec_verb;
        codec->core.exec_verb = cs8409_cs42l83_exec_verb;
/*
        if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00)
        {
                codec->core.exec_verb = cs8409_cs42l83_imac_exec_verb;
        }
        else:
        {
                codec->core.exec_verb = cs8409_cs42l83_macbook_exec_verb;
        }
 */
        codec_dbg(codec, "exec verb setup DONE\n");

	spec->scodecs[CS8409_CODEC0] = &cs8409_cs42l83_codec;
	spec->num_scodecs = 1;
	spec->scodecs[CS8409_CODEC0]->codec = codec;
	spec->scodecs[CS8409_CODEC0]->suspended = 0;
	cs8409_i2c_reset_cache(codec);


        if (explicit)
               {
               }
        else {
               spec->apple = 1;
#ifndef CS8409_NEW_HDA_OPS
               codec->patch_ops = cs_8409_apple_patch_ops;
#endif
        }


	// not sure about these
        // the suppress_vmaster is likely reasonable as the Apple way has no dynamic volume controls on either the 8409 chip
        // or the amp/cs42l83 chips - the volume is set on boot to a fixed level and never changed
	spec->gen.suppress_auto_mute = 1;
	spec->gen.no_primary_hp = 1;
	spec->gen.suppress_vmaster = 1;

        // we probably also want to suppress auto mic

	// dell GPIO pins are : /* GPIO 5 out, 3,4 in */
	// what is true is the cs8409 interrupt GPIO is pin 1
	// aah - the reset GPIO pin is 0x02
	spec->gpio_dir = spec->scodecs[CS8409_CODEC0]->reset_gpio;
	spec->gpio_data = 0;
	if (codec->core.subsystem_id == 0x106b3900) {
		spec->gpio_mask = 0x07;
	}
	else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {
		spec->gpio_mask = 0x0f;
	}
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {
		spec->gpio_mask = 0x0f;
	}
	else {
		dev_info(hda_codec_dev(codec), "UNKNOWN subsystem id 0x%08x",codec->core.subsystem_id);
	}


	// dell init : /* Basic initial sequence for specific hw configuration */


        //snd_array_for_each(&codec->init_pins, i, pin) {
        //snd_array_for_each(&codec->driver_pins, i, pin) {


        // as per Apple we need to fix the pin config for the linein nid (it defaults as no conn, Line Out which messes the auto config)
        // (assuming this swaps as nid swaps for macbook pro/imac)
        // except define device as line in not mic in as per Apple plus make it a jack like
        // the other jack inputs (so 0x00800101 not 0x90a00101 as per Apple)

        //        { }
        //        { }


        // cs8409_fix_caps overrides the jack nid to AC_PINCAP_IMP_SENSE and AC_PINCAP_PRES_DETECT parameters
        // and adds AC_WCAP_UNSOL_CAP to the wcaps
        // - not sure we should do this for AC_WCAP_UNSOL_CAP for Apple
        // - but that depends on how we implement features
        // currently we re-write snd_hda_jack_detect_enable_callback_mst and remove the AC_VERB_SET_UNSOLICITED_ENABLE
        // setup (because we get unsol responses by default)
        // but new idea is could fixup the exec_verb replacement and skip any AC_VERB_SET_UNSOLICITED_ENABLE
        // commands received

	// we have one jack but 2 nids to setup - one for output and one for input
	// the headphone output/input is same for both imac and macbook pros
	// version of cs8409_fix_caps with some debug prints
	cs8409_fix_caps_debug(codec, CS8409_CS42L83_HP_PIN_NID);
	cs8409_fix_caps_debug(codec, CS8409_CS42L83_HP_MIC_PIN_NID);

	// we also need to setup the linein nid (why is there no lineout??)
	// (note that the internal mike is permanent - on the other hand we do need to turn it off if headset with mike
	//  is plugged in???)
        if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {
		cs8409_fix_caps(codec, CS8409_CS42L83_IMAC_LINEIN_PIN_NID);
	} else {
		cs8409_fix_caps(codec, CS8409_CS42L83_MACBOOK_LINEIN_PIN_NID);
	}


        // note that the auto config doesnt issue any PIN_SENSE commands but it does use the PINCAP data
        // check_auto_mute_availability uses the PINCAP to determine if a nid can have a jack
        // via is_jack_detectable - however because suppress_automute is set to 1
        // check_auto_mute_availability exits before calling this function
        // maybe because check_auto_mic_availability is also called which also calls is_jack_detectable
        // and is not suppressed
        // so from this we can gather that all auto_mute/automute functionality must be handled explicitly
        // (and not from eg snd_hda_gen_hp_automute/snd_hda_gen_line_automute)
        // whereas auto_mic functionality is handled by the generic functions eg snd_hda_gen_mic_autoswitch


        // Analysis of jack reporting so far:
        // the default coding for generic jack reporting seems to be as follows:
        // the default snd_hda_jack_unsol_event sets jack_dirty to 1 for the jack entry for the nid
        // connected to the jack
        // calls any callbacks for jack events (as set by snd_hda_jack_detect_enable_callback_mst)
        // and then calls snd_hda_jack_report_sync
        // snd_hda_jack_report_sync is the critically important function
        // this function calls jack_detect_update which uses an AC_VERB_GET_PIN_SENSE verb to detect
        // current jack status then unsets jack_dirty to 0
        // then for all jacks the current pin sense state AND button state is reported to the user level
        // via snd_jack_report (a function of jack.c in core directory)
        // which updates user level with a snd_kctl_jack_report - a function of ctljack.c in core
        // which issues a snd_ctl_notify using SNDRV_CTL_EVENT_MASK_VALUE and the previously prepared
        // pin sense state AND button state


	// tip sense setups done here

        // moved to post auto config


        // use this to cause unsolicited responses to be stored
        // but not run
        spec->block_unsol = 0;

        INIT_LIST_HEAD(&spec->unsol_list);

        for (itm=0; itm<10; itm++)
                { spec->unsol_items_prealloc_used[itm] = 0; }


        // for the moment set initial jack status to not present
        // we will detect if have jack plugged in on boot later
        spec->jack_present = 0;


        spec->headset_type = 0;

        spec->have_mike = 0;

        spec->have_buttons = 0;

        spec->playing = 0;
        spec->capturing = 0;

        spec->headset_play_format_setup_needed = 1;
        spec->headset_capture_format_setup_needed = 1;

        spec->headset_presetup_done = 0;


        // use this to distinguish which unsolicited phase we are in
        // for the moment - we only seem to get a tag of 0x37 and dont see any
        // different tags being setup in OSX logs
        spec->headset_phase = 0;

        spec->headset_enable = 0;


        // setup the intmike and linein nids
        // these are swapped between macbook pros and imacs
        if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00)
        {
                spec->intmike_nid = 0x45;
                spec->intmike_adc_nid = 0x23;
                spec->linein_nid = 0x44;
                spec->linein_amp_nid = 0x22;
        }
        else
        {
                spec->intmike_nid = 0x44;
                spec->intmike_adc_nid = 0x22;
                spec->linein_nid = 0x45;
                spec->linein_amp_nid = 0x23;
        }

        codec_dbg(codec, "intmike_nid     is 0x%02x\n", spec->intmike_nid);
        codec_dbg(codec, "intmike_acc_nid is 0x%02x\n", spec->intmike_adc_nid);


        // ASP is Audio Serial Port
        // DMIC is Digital Microphone Input
        //
        // so it appears that while the intmike/linein nid functions are swapped between macbook pro and imacs
        // the digital mike paths associated with the nids are fixed - which means the digital mike path
        // swaps between macbooks and imac
        // ie nid 0x44 -> 0x22 path 0x82 : 0x0001 ie DMIC1
        // ie nid 0x45 -> 0x23 path 0x82 : 0x0002 ie DMIC2

        // current status 0x82 reg:
        // macbook pro and imac use 0x5400 for speaker amps - ASP1 (nid indpendent??)
        // macbook pro and imac use 0xa800 for headset  amp - ASP2 (nid indpendent??)
        // macbook pro          use 0x0001 for internal mike? - DMIC1 (nid dependent)
        // macbook imac         use 0x0002 for internal mike? - DMIC2 (nid dependent)
        // macbook pro          use 0x0002 for linein? - DMIC2 (nid dependent)
        // macbook imac         use 0x0001 for linein? - DMIC1 (nid dependent)

        // headphone/headset output path
        // nid 0x0a -> 0x2c

        // headset mike path
        // nid 0x3c -> 0x1a

        // combining data from cs4208_...inf with new 8409 updates in patch_cirrus for DEL laptops
        // it seems reg 0x0009 is associated with the digital mikes
        // vendor reg 0x0009 - 0x0023 : DMIC1_MO=10b, DMIC1/2_SR=1
        //                   - 0x0003 : DMIC1_MO=00b, DMIC1/2_SR=1
        //                   - 0x0043 : DMIC2_MO=01b, DMIC1/2_SR=1
        //                   - 0x0083 : DMIC2_MO=10b, DMIC1/2_SR=1 - this is my guess
        // note that Apple also sets bit 0x0010 which so far is undocumented as is not consistent with above data
        //                   - 0x0033 : DMIC1_MO=11b, DMIC1/2_SR=1
        //                   - 0x0093 : DMIC2_MO=10b, DMIC1_MO=01b?, DMIC1/2_SR=1

        // it appears we need to swap a number of vendor node register fields because of the above path swap
        // vendor reg 0x0009 - associated with internal mike from macbook pros
        //      OSX function setConnectionSelect
        //      macbook pro init        0x0013 -> 0x0033 ie 0x0020 bit set
        //             imac init        0x0013 -> 0x0093 ie 0x0080 bit set
        if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00)
        {
                spec->reg9_intmike_dmic_mo = 0x0080;    // DMIC2_MO=10b
        }
        else
        {
                spec->reg9_intmike_dmic_mo = 0x0020;    // DMIC1_MO=10b
        }

        // vendor reg 0x0082 - this is a very complex reg
        //                   - it appears to contain 2 sort of separate items - the ASP1 and ASP2 enables and the DMIC1/DMIC2 SCL enables
        //                   - 0xfc03 : ASP1/2_xxx_EN=1, ASP1/2_MCLK_EN=0, DMIC1/2_SCL_EN=1 (was DMIC1_SCL_EN in comments but thinks thats wrong given below)
        //                   - 0xfc01 : (ASP1/2_xxx_EN = 1, ASP1/2_MCLK_EN = 0, DMIC1_SCL_EN = 1)
        //                   - 0xff03 : (ASP1/2_xxx_EN = 1, DMIC1/2_SCL_EN = 1)
        //                   - 0xfd02 : (ASP1/2_xxx_EN = 1, ASP2_MCLK_EN = 0, DMIC2_SCL_EN = 1)
        //                   - 0xfe03 : (ASP1/2_xxx_EN = 1, ASP1_MCLK_EN = 0, DMIC1/2_SCL_EN = 1)
        //                   - so (ASP1_MCLK_EN is 0x0100 and ASP2_MCLK_EN is 0x0200)
        //                   - from the OSX codes we seem to have
        //                   - 0xa800 : ASP2_xxx_EN = 1, ASP1/2_MCLK_EN = 0
        //                   - 0x5400 : ASP1_xxx_EN = 1, ASP1/2_MCLK_EN = 0

        // vendor reg 0x0082 - we need to update the DMIC bit fields but not the ASP bit fields for macbook/imac switch
        if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00)
        {
                spec->reg82_intmike_dmic_scl = 0x0002;   // DMIC2_SCL_EN
                spec->reg82_linein_dmic_scl = 0x0001;    // DMIC1_SCL_EN
        }
        else
        {
                spec->reg82_intmike_dmic_scl = 0x0001;   // DMIC1_SCL_EN
                spec->reg82_linein_dmic_scl = 0x0002;    // DMIC2_SCL_EN
        }


        // the jack detect enable callback can be either in PRE_PROBE or PROBE phase

        codec_dbg(codec, "cs 8409 jack used %d\n", codec->jacktbl_used);

        // we need to figure out how to setup the jack detect callback
        // not clear what nid should be used - 0x01 or 0x47
        // added a tag argument because we seem to get a tag
        // so far the tag seems to be 0x37


        // so it appears we dont get interrupts in the auto config stage

       if (!explicit)
       {

              codec_dbg(codec, "pre cs_8409_apple_parse_auto_config\n");

              err = cs_8409_apple_parse_auto_config(codec);
              if (err < 0)
                      goto error;

              codec_dbg(codec, "post cs_8409_apple_parse_auto_config\n");
       }


       // dump the rates/format of the afg node
       // still havent figured out how the user space gets the allowed formats
       // ah - may have figured this
       // except that at this point this is NULL - we need to be after build pcms
       //info = spec->gen.pcm_rec[0];
       //       hinfo = &(info->stream[SNDRV_PCM_STREAM_PLAYBACK]);


	// the following code would be the HDA_FIXUP_ACT_PROBE phase


        // new idea to try and use the gated/gating jack function as we have only one jack
        // and this seems to be what gating/gated jacks seem to be designed for


	// this is how to fix the format for the streams
	// dell : /* Fix Sample Rate to 48kHz */


	spec->gen.pcm_playback_hook = cs_8409_playback_pcm_hook_cleanup_locked;

	spec->gen.pcm_capture_hook = cs_8409_capture_pcm_hook_cleanup_locked;

	spec->gen.automute_hook = cs_8409_automute;


	// so this seems to be how we setup volume controls for the headphones
	// - but this sets up controls on the 8409 to directly update the cs42l42
	// - this is not how apple does things - all volume controls must occur
        // prior to this driver
        // the problem is this means we need some pulse/alsa configuration to setup
        // such controls

	// del : /* Set initial DMIC volume to -26 dB */
        //                                      HDA_INPUT, 0, 0xff, 0x19);
        //                        &cs42l42_dac_volume_mixer);
        //                        &cs42l42_adc_volume_mixer);

	if (codec->core.subsystem_id == 0x106b1000 ||
	    codec->core.subsystem_id == 0x106b0f00 ||
	    codec->core.subsystem_id == 0x106b0e00) {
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
				  &cs_8409_apple_hp_sw_ctrl)) {
		err = -ENOMEM;
		goto error;
	}
	if (!snd_hda_gen_add_kctl(&spec->gen, "Mic Capture Volume",
				  &cs_8409_apple_mic_vol_ctrl) ||
	    !snd_hda_gen_add_kctl(&spec->gen, "Mic Capture Switch",
				  &cs_8409_apple_mic_sw_ctrl) ||
	    !snd_hda_gen_add_kctl(&spec->gen, "Mic Boost Volume",
				  &cs_8409_apple_mic_boost_ctrl)) {
		err = -ENOMEM;
		goto error;
	}


	// del : /* Disable Unsolicited Response during boot */


	snd_hda_codec_set_name(codec, "CS8409/CS42L83");

	codec_dbg(codec, "cs 8409 jack used post %d\n", codec->jacktbl_used);

       err = cs_8409_boot_setup(codec);
       if (err < 0)
               goto error;
       cs_8409_apple_save_gpio_state(codec);
       if (register_pm_notifier(&spec->pm_nb) == 0)
               spec->pm_nb_registered = true;

       // update the headset phase
       spec->headset_phase = 2;

       spec->play_init = 0;
       spec->capture_init = 0;
       spec->play_init_count = 0;
       spec->capture_init_count = 0;

       // init the last play time
       ktime_get_real_ts64(&(spec->last_play_time));
       ktime_get_real_ts64(&(spec->first_play_time));

       codec_dbg(codec, "Post Patching for CS8409 Apple\n");

       return 0;

 error:
       cs8409_apple_free(codec);
       return err;
}


// for the moment split the new code into an include file

// new function to use "vendor" defined commands to run
// a specific code
// has to be here to use functions defined in patch_cirrus_new84.h


