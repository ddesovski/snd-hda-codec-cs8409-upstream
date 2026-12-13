/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Apple CS8409 TDM/amp hardware programming & headset state machine */

#include "cs8409-apple.h"

struct hda_cvt_setup {
        hda_nid_t nid;
        u8 stream_tag;
        u8 channel_id;
        u16 format_id;
        unsigned char active;   /* cvt is currently used */
        unsigned char dirty;    /* setups should be cleared */
};

// we now setup our local cache data in the spec structure
// - cvt_setups is an opaque pointer type so we can see it here
// but we dont know how to access the data - except by re-defining hda_cvt_setup as above

/* get or create a cache entry for the given audio converter NID */
static struct hda_cvt_setup *
get_hda_cvt_setup_8409(struct hda_codec *codec, hda_nid_t nid)
{
        struct hda_cvt_setup *p;
        int i;

        snd_array_for_each(&codec->cvt_setups, i, p) {
                if (p->nid == nid)
                        return p;
        }
        p = snd_array_new(&codec->cvt_setups);
        if (p)
                p->nid = nid;
        return p;
}


// so we actually need both versions - one using the hda_cvt_setup struct
// and one using our local hda_cvt_setup_apple struct

static struct hda_cvt_setup_apple *
get_hda_cvt_setup_apple_8409(struct hda_codec *codec, hda_nid_t nid)
{
        struct cs8409_apple_spec *spec = codec->spec;

	switch (nid)
	{
		case 0x02:
			return &spec->nid_0x02;
		case 0x03:
			return &spec->nid_0x03;
		case 0x0a:
			return &spec->nid_0x0a;
		case 0x22:
			return &spec->nid_0x22;
		case 0x23:
			return &spec->nid_0x23;
		case 0x1a:
			return &spec->nid_0x1a;
		default:
			break;
	}

	codec_err(codec, "get_hda_cvt_setup_apple_8409: UNKNOWN NID!! 0x%02x\n", nid);

	return NULL;
}

static void cs_8409_dump_stream_format(struct hda_codec *codec, hda_nid_t nid)
{
        struct hda_cvt_setup *p = NULL;
        struct hda_cvt_setup *found = NULL;
        int i;

	// use explicit search so we dont create one if doesnt exist

        for (i = 0; i < codec->cvt_setups.used; i++) {
                p = snd_array_elem(&codec->cvt_setups, i);
                if (p->nid == nid) {
                        found = p;
                        break;
                }
        }

        if (found != NULL)
                mycodec_dbg(codec, "cs_8409_dump_stream_format: NID=0x%x, codec cached values: stream=0x%x, channel=%d, format=0x%x\n", nid, found->stream_tag, found->channel_id, found->format_id);
        else
                mycodec_dbg(codec, "cs_8409_dump_stream_format: NID=0x%x, codec cached values: NULL\n", nid);
}


// so what do I want this to do
// the stream format will be stored in the hda_cvt_setup (at what stage is this valid??)
// - we want to remove the Apple specific stream format/channel setup
// and just call snd_hda_setup_stream - but we need the actual stream format for this
// - hopefully getting from the hda_cvt_setup struct
// unfortunately this idea of storing in the hda_cvt_setup table turns out to be not useful
// as at end of snd_hda_codec_prepare it clears out (ie zeros) all unused/inactive cache entries
// so we have to store in a separate cache using our own copied definition for hda_cvt_setup
// hda_cvt_setup_apple


// the following 2 functions are used in the sync converter functions
// where apple essentially disables streaming (set stream id to 0) updates some vendor nid parameters
// then restores streaming
// so we store the stream info in a local variable copy and set it to the unused stream id ie stream id of 0
// then cs_8409_update_from_save_stream_format sets it back to what it was
// note that the format is unchanged for these operations
// the main reason for doing it this way is because of the caching used in snd_hda_codec_setup_stream
// - if we just sent the hda verbs then the cached data in snd_hda_codec_setup_stream
// would be inconsistent with the actual state of streaming on the nid

static void cs_8409_save_and_clear_stream_format(struct hda_codec *codec, hda_nid_t nid, struct hda_cvt_setup *savep)
{
        struct hda_cvt_setup *p = NULL;

        mycodec_dbg(codec, "cs_8409_save_and_clear_stream_format nid 0x%02x\n", nid);

        // use this to save the stream format and clear the stream id and channel

        p = get_hda_cvt_setup_8409(codec, nid);
        if (!p) {
                memset(savep, 0, sizeof(*savep));
                codec_err(codec, "cs_8409_save_and_clear_stream_format: failed to allocate cvt_setup for nid 0x%02x\n", nid);
                return;
        }

        savep->stream_tag = p->stream_tag;
        savep->channel_id = p->channel_id;
        savep->format_id = p->format_id;

        snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000);
}

static void cs_8409_update_from_save_stream_format(struct hda_codec *codec, hda_nid_t nid, struct hda_cvt_setup *savep, int update_stream_id, int update_format_id)
{
        struct hda_cvt_setup *p = NULL;

        mycodec_dbg(codec, "cs_8409_update_from_save_stream_format nid 0x%02x\n", nid);

        // so this will ensure the format is re-updated

        p = get_hda_cvt_setup_8409(codec, nid);
        if (!p) {
                codec_err(codec, "cs_8409_update_from_save_stream_format: failed to allocate cvt_setup for nid 0x%02x\n", nid);
                return;
        }

        if (update_stream_id)
        {
                p->stream_tag = 0;
                p->channel_id = 0;
        }
        if (update_format_id)
                p->format_id = 0;

        mycodec_info(codec, "cs_8409_update_from_save_stream_format tag 0x%08x chnl 0x%08x fmt 0x%08x\n", savep->stream_tag, savep->channel_id, savep->format_id);

        snd_hda_codec_setup_stream(codec, nid, savep->stream_tag, savep->channel_id, savep->format_id);
}


// so these are the crucial routines for setting our local cached copy of the stream info (in the spec structure)
// we use a different struct definition (hda_cvt_setup_apple) to keep the re-definition of hda_cvt_setup more local
// note that this stream info is only stored once per stream prepare function call
//      and this routine always updates from that initial data

static void cs_8409_really_update_stream_format(struct hda_codec *codec, hda_nid_t nid, int update_format_id, int update_stream_id, unsigned int new_channel_id)
{
        struct hda_cvt_setup *p = NULL;
        struct hda_cvt_setup_apple *papl = NULL;
        u32 stream_tag_sv = 0;
        int channel_id_sv = 0;
        int format_id_sv = 0;

        mycodec_dbg(codec, "cs_8409_really_update_stream_format nid 0x%02x updfmt %d updstrmid %d nchnlid %d\n", nid, update_format_id, update_stream_id, new_channel_id);

        // so here we take our local cached format and save locally, clear out the cached values
        // then call snd_hda_codec_setup_stream with the cached values
        // this will ensure we update the HDA with the stream format

        // maybe now we should just update from our local stored version??

        papl = get_hda_cvt_setup_apple_8409(codec, nid);

        if (papl != NULL)
        {
                stream_tag_sv = papl->stream_tag;
                channel_id_sv = papl->channel_id;
                format_id_sv = papl->format_id;
        }
        else
        {
                codec_err(codec, "cs_8409_really_update_stream_format bad nid 0x%02x FAIL!!\n", nid);
                return;
        }


        p = get_hda_cvt_setup_8409(codec, nid);
        if (!p) {
                codec_err(codec, "cs_8409_really_update_stream_format: failed to allocate cvt_setup for nid 0x%02x\n", nid);
                return;
        }

        mycodec_info(codec, "cs_8409_really_update_stream_format cached    tag 0x%08x chnl 0x%08x fmt 0x%08x\n", papl->stream_tag, papl->channel_id, papl->format_id);

        if (update_stream_id)
        {
                p->stream_tag = 0;
                p->channel_id = 0;
        }
        if (update_format_id)
                p->format_id = 0;

        mycodec_info(codec, "cs_8409_really_update_stream_format to update tag 0x%08x chnl 0x%08x fmt 0x%08x\n", p->stream_tag, p->channel_id, p->format_id);

        if (update_stream_id == 2)
                mycodec_info(codec, "cs_8409_really_update_stream_format new       tag 0x%08x chnl 0x%08x fmt 0x%08x\n", stream_tag_sv, new_channel_id, format_id_sv);
        else
                mycodec_info(codec, "cs_8409_really_update_stream_format new       tag 0x%08x chnl 0x%08x fmt 0x%08x\n", stream_tag_sv, channel_id_sv, format_id_sv);

        cs_8409_dump_stream_format(codec, nid);

        if (update_stream_id == 2)
            snd_hda_codec_setup_stream(codec, nid, stream_tag_sv, new_channel_id, format_id_sv);
        else
            snd_hda_codec_setup_stream(codec, nid, stream_tag_sv, channel_id_sv, format_id_sv);
}

// remove function from compile so get error when building if use it

static void cs_8409_store_stream_format(struct hda_codec *codec, hda_nid_t nid, unsigned int stream_tag, unsigned int format)
{
        struct hda_cvt_setup_apple *papl = NULL;

        mycodec_dbg(codec, "cs_8409_store_stream_format nid 0x%02x\n",nid);

        cs_8409_dump_stream_format(codec, nid);

        // this functions sets up our local cached stream save store
        // NOTA BENE we do not do the update here - we are relying that this will be done by a call to
        // cs_8409_really_update_stream_format now we have set the format correctly

        papl = get_hda_cvt_setup_apple_8409(codec, nid);

        if (papl != NULL)
        {
                // NOTA BENE - we do not set the channel id here - this will be done by cs_8409_really_update_stream_format

                papl->stream_tag = stream_tag;
                papl->channel_id = 0;
                papl->format_id = format;

                mycodec_info(codec, "cs_8409_store_stream_format cached    tag 0x%08x chnl 0x%08x fmt 0x%08x\n", papl->stream_tag, papl->channel_id, papl->format_id);
	}
	else
                codec_err(codec, "cs_8409_store_stream_format bad nid 0x%02x FAIL!!\n", nid);

        mycodec_dbg(codec, "end cs_8409_store_stream_format\n");
}


//static struct nid_path *get_input_path(struct hda_codec *codec, int adc_idx, int imux_idx)

// modified from init_input_src to switch the inputs on headset plugin/unplug events
static void switch_input_src(struct hda_codec *codec)
{
	struct hda_gen_spec *spec = codec->spec;
	struct hda_input_mux *imux = &spec->input_mux;
	struct nid_path *path;
	int i, c, nums;
	mycodec_dbg(codec, "switch_input_src enter\n");

	nums = spec->num_adc_nids;

	mycodec_dbg(codec, "switch_input_src num adc nids %d %d\n",nums,spec->dyn_adc_switch);

	for (c = 0; c < nums; c++) {
		mycodec_dbg(codec, "switch_input_src num_items %d\n",imux->num_items);
		for (i = 0; i < imux->num_items; i++) {
			//path = get_input_path(codec, c, i);
	                path = snd_hda_get_path_from_idx(codec, spec->input_paths[i][c]);
			if (path) {
				int in;
				mycodec_dbg(codec, "switch_input_src path active %d\n",active);
				for (in = path->depth - 1; in >= 0; in--) {
					mycodec_dbg(codec, "switch_input_src path nid %d: 0x%02x\n",in,tnid);
				}
				if (path->active) {
					mycodec_dbg(codec, "switch_input_src path nid 0x%02x deactivate\n",path->path[1]);
					snd_hda_activate_path(codec, path, false, false);
				} else {
					mycodec_dbg(codec, "switch_input_src path nid 0x%02x   activate\n",path->path[1]);
					snd_hda_activate_path(codec, path, true, false);
				}
			}
			else {
				mycodec_dbg(codec, "switch_input_src path NULL\n");
			}
		}
	}

	mycodec_dbg(codec, "switch_input_src exit\n");
}


static int read_gpio_status_check(struct hda_codec *codec);

// only needed if wish to test the version using the mb141 logs
// cs_8409_boot_setup_real now supposed to do both machines


// macbook pro subsystem ids
// 14,1 0x106b3300
// 14,2 0x106b3600
// 14,3 0x106b3900

// imac subsystem ids
// 18,1 0x106b0e00
// 18,2 0x106b0f00
// 18,3 0x106b1000
// 19,1 0x106b1000


static int cs_8409_real_config(struct hda_codec *codec);





static void setup_reset_and_clear(struct hda_codec *codec)
{

        // so now really dont know why I skipped all this - maybe because they
        // almost entirely reads??
        // - except it does clear all the pin configs
        // plus does a DBL init

        int retval;


        mycodec_info(codec, "command nid start setup_node_reset_and_clear\n");

        retval = snd_hda_codec_read_check(codec, 0x00, 0, AC_VERB_PARAMETERS, 0x00000000, 0x10138409, 1); // 0x000f0000
        retval = snd_hda_codec_read_check(codec, 0x00, 0, AC_VERB_PARAMETERS, 0x00000002, 0x00100100, 2); // 0x000f0002
        retval = snd_hda_codec_read_check(codec, 0x00, 0, AC_VERB_PARAMETERS, 0x00000000, 0x10138409, 3); // 0x000f0000
        retval = snd_hda_codec_read_check(codec, 0x00, 0, AC_VERB_PARAMETERS, 0x00000002, 0x00100100, 4); // 0x000f0002
        retval = snd_hda_codec_read_check(codec, 0x00, 0, AC_VERB_PARAMETERS, 0x00000004, 0x00010001, 5); // 0x000f0004

        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x00000004, 0x00020046, 6); // 0x001f0004
        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000101, 7); // 0x001f0005
        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_SUBSYSTEM_ID, 0x00000000, 0x106b3900, 8); // 0x001f2000

        retval = snd_hda_codec_read_check(codec, 0x00, 0, AC_VERB_PARAMETERS, 0x00000000, 0x10138409, 9); // 0x000f0000
        retval = snd_hda_codec_read_check(codec, 0x00, 0, AC_VERB_PARAMETERS, 0x00000002, 0x00100100, 10); // 0x000f0002

        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x0000000f, 0xe0000019, 11); // 0x001f000f


        // AppleHDACodecGeneric::start(IOService*)


        snd_hda_double_reset(codec);

        retval = snd_hda_codec_read_check(codec, 0x00, 0, AC_VERB_PARAMETERS, 0x00000000, 0x10138409, 13); // 0x000f0000
        retval = snd_hda_codec_read_check(codec, 0x00, 0, AC_VERB_PARAMETERS, 0x00000002, 0x00100100, 14); // 0x000f0002


        // AppleHDANode::initForNodeID(unsigned short, OSObject*, OSObject*)

        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000101, 15); // 0x001f0005
        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x0000000f, 0xe0000019, 16); // 0x001f000f
        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x001a017f, 17); // 0x001f000a
        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000001, 18); // 0x001f000b
        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 19); // 0x001f0012
        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 20); // 0x001f000d


        // AppleHDAFunctionGroup::initForNodeID??

        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);

        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_SUBSYSTEM_ID, 0x00000000, 0x106b3900, 22); // 0x001f2000
        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x00000008, 0x00010000, 23); // 0x001f0008

        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DIRECTION, 0x00000000, 0x00000000, 24); // 0x001f1700

        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x00000011, 0xc0000008, 25); // 0x001f0011

        mycodec_info(codec, "command nid start setup_node_reset_and_clear end\n");

}

static void init_read_all_nodes(struct hda_codec *codec)
{
        int retval;


        // get node count
        // note that there are 4 so called VirtualWidgets which are indexed after the 0x46 count from
        // the vendor node at 0x47
        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_PARAMETERS, 0x00000004, 0x00020046, 26); // 0x001f0004


        // so apple reads parameters from all nodes
        // but setting pin nodes SET_PIN_WIDGET_CONTROL to 0

        // this appears to be a loop of calls to AppleHDAWidgetCS8409::initForNodeID for each node
        // this calls AppleHDAWidget::initForNodeID(unsigned short, OSObject*, OSObject*)  for each node
        // and specifically deals with the BEEP node

        retval = snd_hda_codec_read_check(codec, 0x02, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 27); // 0x002f0005
        retval = snd_hda_codec_read_check(codec, 0x02, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 28); // 0x002f0009
        retval = snd_hda_codec_read_check(codec, 0x02, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 29); // 0x002f000f
        retval = snd_hda_codec_read_check(codec, 0x02, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 30); // 0x002f000a
        retval = snd_hda_codec_read_check(codec, 0x02, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 31); // 0x002f000b
        retval = snd_hda_codec_read_check(codec, 0x02, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 32); // 0x002f0012
        retval = snd_hda_codec_read_check(codec, 0x02, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 33); // 0x002f000d
        retval = snd_hda_codec_read_check(codec, 0x02, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 34); // 0x002f0009

        retval = snd_hda_codec_read_check(codec, 0x03, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 36); // 0x003f0005
        retval = snd_hda_codec_read_check(codec, 0x03, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 37); // 0x003f0009
        retval = snd_hda_codec_read_check(codec, 0x03, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 38); // 0x003f000f
        retval = snd_hda_codec_read_check(codec, 0x03, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 39); // 0x003f000a
        retval = snd_hda_codec_read_check(codec, 0x03, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 40); // 0x003f000b
        retval = snd_hda_codec_read_check(codec, 0x03, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 41); // 0x003f0012
        retval = snd_hda_codec_read_check(codec, 0x03, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 42); // 0x003f000d
        retval = snd_hda_codec_read_check(codec, 0x03, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 43); // 0x003f0009

        retval = snd_hda_codec_read_check(codec, 0x04, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 45); // 0x004f0005
        retval = snd_hda_codec_read_check(codec, 0x04, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 46); // 0x004f0009
        retval = snd_hda_codec_read_check(codec, 0x04, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 47); // 0x004f000f
        retval = snd_hda_codec_read_check(codec, 0x04, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 48); // 0x004f000a
        retval = snd_hda_codec_read_check(codec, 0x04, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 49); // 0x004f000b
        retval = snd_hda_codec_read_check(codec, 0x04, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 50); // 0x004f0012
        retval = snd_hda_codec_read_check(codec, 0x04, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 51); // 0x004f000d
        retval = snd_hda_codec_read_check(codec, 0x04, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 52); // 0x004f0009
        retval = snd_hda_codec_read_check(codec, 0x05, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 54); // 0x005f0005
        retval = snd_hda_codec_read_check(codec, 0x05, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 55); // 0x005f0009
        retval = snd_hda_codec_read_check(codec, 0x05, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 56); // 0x005f000f
        retval = snd_hda_codec_read_check(codec, 0x05, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 57); // 0x005f000a
        retval = snd_hda_codec_read_check(codec, 0x05, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 58); // 0x005f000b
        retval = snd_hda_codec_read_check(codec, 0x05, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 59); // 0x005f0012
        retval = snd_hda_codec_read_check(codec, 0x05, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 60); // 0x005f000d
        retval = snd_hda_codec_read_check(codec, 0x05, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 61); // 0x005f0009
        retval = snd_hda_codec_read_check(codec, 0x06, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 63); // 0x006f0005
        retval = snd_hda_codec_read_check(codec, 0x06, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 64); // 0x006f0009
        retval = snd_hda_codec_read_check(codec, 0x06, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 65); // 0x006f000f
        retval = snd_hda_codec_read_check(codec, 0x06, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 66); // 0x006f000a
        retval = snd_hda_codec_read_check(codec, 0x06, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 67); // 0x006f000b
        retval = snd_hda_codec_read_check(codec, 0x06, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 68); // 0x006f0012
        retval = snd_hda_codec_read_check(codec, 0x06, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 69); // 0x006f000d
        retval = snd_hda_codec_read_check(codec, 0x06, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 70); // 0x006f0009
        retval = snd_hda_codec_read_check(codec, 0x07, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 72); // 0x007f0005
        retval = snd_hda_codec_read_check(codec, 0x07, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 73); // 0x007f0009
        retval = snd_hda_codec_read_check(codec, 0x07, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 74); // 0x007f000f
        retval = snd_hda_codec_read_check(codec, 0x07, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 75); // 0x007f000a
        retval = snd_hda_codec_read_check(codec, 0x07, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 76); // 0x007f000b
        retval = snd_hda_codec_read_check(codec, 0x07, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 77); // 0x007f0012
        retval = snd_hda_codec_read_check(codec, 0x07, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 78); // 0x007f000d
        retval = snd_hda_codec_read_check(codec, 0x07, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 79); // 0x007f0009
        retval = snd_hda_codec_read_check(codec, 0x08, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 81); // 0x008f0005
        retval = snd_hda_codec_read_check(codec, 0x08, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 82); // 0x008f0009
        retval = snd_hda_codec_read_check(codec, 0x08, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 83); // 0x008f000f
        retval = snd_hda_codec_read_check(codec, 0x08, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 84); // 0x008f000a
        retval = snd_hda_codec_read_check(codec, 0x08, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 85); // 0x008f000b
        retval = snd_hda_codec_read_check(codec, 0x08, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 86); // 0x008f0012
        retval = snd_hda_codec_read_check(codec, 0x08, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 87); // 0x008f000d
        retval = snd_hda_codec_read_check(codec, 0x08, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 88); // 0x008f0009
        retval = snd_hda_codec_read_check(codec, 0x09, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 90); // 0x009f0005
        retval = snd_hda_codec_read_check(codec, 0x09, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 91); // 0x009f0009
        retval = snd_hda_codec_read_check(codec, 0x09, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 92); // 0x009f000f
        retval = snd_hda_codec_read_check(codec, 0x09, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 93); // 0x009f000a
        retval = snd_hda_codec_read_check(codec, 0x09, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 94); // 0x009f000b
        retval = snd_hda_codec_read_check(codec, 0x09, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 95); // 0x009f0012
        retval = snd_hda_codec_read_check(codec, 0x09, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 96); // 0x009f000d
        retval = snd_hda_codec_read_check(codec, 0x09, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 97); // 0x009f0009
        retval = snd_hda_codec_read_check(codec, 0x0a, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 99); // 0x00af0005
        retval = snd_hda_codec_read_check(codec, 0x0a, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 100); // 0x00af0009
        retval = snd_hda_codec_read_check(codec, 0x0a, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 101); // 0x00af000f
        retval = snd_hda_codec_read_check(codec, 0x0a, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 102); // 0x00af000a
        retval = snd_hda_codec_read_check(codec, 0x0a, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 103); // 0x00af000b
        retval = snd_hda_codec_read_check(codec, 0x0a, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 104); // 0x00af0012
        retval = snd_hda_codec_read_check(codec, 0x0a, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 105); // 0x00af000d
        retval = snd_hda_codec_read_check(codec, 0x0a, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 106); // 0x00af0009
        retval = snd_hda_codec_read_check(codec, 0x0b, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 108); // 0x00bf0005
        retval = snd_hda_codec_read_check(codec, 0x0b, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 109); // 0x00bf0009
        retval = snd_hda_codec_read_check(codec, 0x0b, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 110); // 0x00bf000f
        retval = snd_hda_codec_read_check(codec, 0x0b, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 111); // 0x00bf000a
        retval = snd_hda_codec_read_check(codec, 0x0b, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 112); // 0x00bf000b
        retval = snd_hda_codec_read_check(codec, 0x0b, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 113); // 0x00bf0012
        retval = snd_hda_codec_read_check(codec, 0x0b, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 114); // 0x00bf000d
        retval = snd_hda_codec_read_check(codec, 0x0b, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 115); // 0x00bf0009
        retval = snd_hda_codec_read_check(codec, 0x0c, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 117); // 0x00cf0005
        retval = snd_hda_codec_read_check(codec, 0x0c, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 118); // 0x00cf0009
        retval = snd_hda_codec_read_check(codec, 0x0c, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 119); // 0x00cf000f
        retval = snd_hda_codec_read_check(codec, 0x0c, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 120); // 0x00cf000a
        retval = snd_hda_codec_read_check(codec, 0x0c, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 121); // 0x00cf000b
        retval = snd_hda_codec_read_check(codec, 0x0c, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 122); // 0x00cf0012
        retval = snd_hda_codec_read_check(codec, 0x0c, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 123); // 0x00cf000d
        retval = snd_hda_codec_read_check(codec, 0x0c, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 124); // 0x00cf0009
        retval = snd_hda_codec_read_check(codec, 0x0d, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 126); // 0x00df0005
        retval = snd_hda_codec_read_check(codec, 0x0d, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 127); // 0x00df0009
        retval = snd_hda_codec_read_check(codec, 0x0d, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 128); // 0x00df000f
        retval = snd_hda_codec_read_check(codec, 0x0d, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 129); // 0x00df000a
        retval = snd_hda_codec_read_check(codec, 0x0d, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 130); // 0x00df000b
        retval = snd_hda_codec_read_check(codec, 0x0d, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 131); // 0x00df0012
        retval = snd_hda_codec_read_check(codec, 0x0d, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 132); // 0x00df000d
        retval = snd_hda_codec_read_check(codec, 0x0d, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 133); // 0x00df0009
        retval = snd_hda_codec_read_check(codec, 0x0e, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 135); // 0x00ef0005
        retval = snd_hda_codec_read_check(codec, 0x0e, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 136); // 0x00ef0009
        retval = snd_hda_codec_read_check(codec, 0x0e, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 137); // 0x00ef000f
        retval = snd_hda_codec_read_check(codec, 0x0e, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 138); // 0x00ef000a
        retval = snd_hda_codec_read_check(codec, 0x0e, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 139); // 0x00ef000b
        retval = snd_hda_codec_read_check(codec, 0x0e, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 140); // 0x00ef0012
        retval = snd_hda_codec_read_check(codec, 0x0e, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 141); // 0x00ef000d
        retval = snd_hda_codec_read_check(codec, 0x0e, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 142); // 0x00ef0009
        retval = snd_hda_codec_read_check(codec, 0x0f, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 144); // 0x00ff0005
        retval = snd_hda_codec_read_check(codec, 0x0f, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 145); // 0x00ff0009
        retval = snd_hda_codec_read_check(codec, 0x0f, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 146); // 0x00ff000f
        retval = snd_hda_codec_read_check(codec, 0x0f, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 147); // 0x00ff000a
        retval = snd_hda_codec_read_check(codec, 0x0f, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 148); // 0x00ff000b
        retval = snd_hda_codec_read_check(codec, 0x0f, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 149); // 0x00ff0012
        retval = snd_hda_codec_read_check(codec, 0x0f, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 150); // 0x00ff000d
        retval = snd_hda_codec_read_check(codec, 0x0f, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 151); // 0x00ff0009
        retval = snd_hda_codec_read_check(codec, 0x10, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 153); // 0x010f0005
        retval = snd_hda_codec_read_check(codec, 0x10, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 154); // 0x010f0009
        retval = snd_hda_codec_read_check(codec, 0x10, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 155); // 0x010f000f
        retval = snd_hda_codec_read_check(codec, 0x10, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 156); // 0x010f000a
        retval = snd_hda_codec_read_check(codec, 0x10, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 157); // 0x010f000b
        retval = snd_hda_codec_read_check(codec, 0x10, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 158); // 0x010f0012
        retval = snd_hda_codec_read_check(codec, 0x10, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 159); // 0x010f000d
        retval = snd_hda_codec_read_check(codec, 0x10, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 160); // 0x010f0009
        retval = snd_hda_codec_read_check(codec, 0x11, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 162); // 0x011f0005
        retval = snd_hda_codec_read_check(codec, 0x11, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 163); // 0x011f0009
        retval = snd_hda_codec_read_check(codec, 0x11, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 164); // 0x011f000f
        retval = snd_hda_codec_read_check(codec, 0x11, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 165); // 0x011f000a
        retval = snd_hda_codec_read_check(codec, 0x11, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 166); // 0x011f000b
        retval = snd_hda_codec_read_check(codec, 0x11, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 167); // 0x011f0012
        retval = snd_hda_codec_read_check(codec, 0x11, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 168); // 0x011f000d
        retval = snd_hda_codec_read_check(codec, 0x11, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00060001, 169); // 0x011f0009
        retval = snd_hda_codec_read_check(codec, 0x12, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 171); // 0x012f0005
        retval = snd_hda_codec_read_check(codec, 0x12, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 172); // 0x012f0009
        retval = snd_hda_codec_read_check(codec, 0x12, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 173); // 0x012f000f
        retval = snd_hda_codec_read_check(codec, 0x12, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 174); // 0x012f000a
        retval = snd_hda_codec_read_check(codec, 0x12, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 175); // 0x012f000b
        retval = snd_hda_codec_read_check(codec, 0x12, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 176); // 0x012f0012
        retval = snd_hda_codec_read_check(codec, 0x12, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 177); // 0x012f000d
        retval = snd_hda_codec_read_check(codec, 0x12, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 178); // 0x012f0009
        retval = snd_hda_codec_read_check(codec, 0x12, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 179); // 0x012f000e
        retval = snd_hda_codec_read_check(codec, 0x12, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000034, 180); // 0x012f0200
        retval = snd_hda_codec_read_check(codec, 0x13, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 182); // 0x013f0005
        retval = snd_hda_codec_read_check(codec, 0x13, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 183); // 0x013f0009
        retval = snd_hda_codec_read_check(codec, 0x13, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 184); // 0x013f000f
        retval = snd_hda_codec_read_check(codec, 0x13, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 185); // 0x013f000a
        retval = snd_hda_codec_read_check(codec, 0x13, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 186); // 0x013f000b
        retval = snd_hda_codec_read_check(codec, 0x13, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 187); // 0x013f0012
        retval = snd_hda_codec_read_check(codec, 0x13, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 188); // 0x013f000d
        retval = snd_hda_codec_read_check(codec, 0x13, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 189); // 0x013f0009
        retval = snd_hda_codec_read_check(codec, 0x13, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 190); // 0x013f000e
        retval = snd_hda_codec_read_check(codec, 0x13, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000035, 191); // 0x013f0200
        retval = snd_hda_codec_read_check(codec, 0x14, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 193); // 0x014f0005
        retval = snd_hda_codec_read_check(codec, 0x14, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 194); // 0x014f0009
        retval = snd_hda_codec_read_check(codec, 0x14, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 195); // 0x014f000f
        retval = snd_hda_codec_read_check(codec, 0x14, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 196); // 0x014f000a
        retval = snd_hda_codec_read_check(codec, 0x14, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 197); // 0x014f000b
        retval = snd_hda_codec_read_check(codec, 0x14, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 198); // 0x014f0012
        retval = snd_hda_codec_read_check(codec, 0x14, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 199); // 0x014f000d
        retval = snd_hda_codec_read_check(codec, 0x14, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 200); // 0x014f0009
        retval = snd_hda_codec_read_check(codec, 0x14, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 201); // 0x014f000e
        retval = snd_hda_codec_read_check(codec, 0x14, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000036, 202); // 0x014f0200
        retval = snd_hda_codec_read_check(codec, 0x15, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 204); // 0x015f0005
        retval = snd_hda_codec_read_check(codec, 0x15, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 205); // 0x015f0009
        retval = snd_hda_codec_read_check(codec, 0x15, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 206); // 0x015f000f
        retval = snd_hda_codec_read_check(codec, 0x15, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 207); // 0x015f000a
        retval = snd_hda_codec_read_check(codec, 0x15, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 208); // 0x015f000b
        retval = snd_hda_codec_read_check(codec, 0x15, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 209); // 0x015f0012
        retval = snd_hda_codec_read_check(codec, 0x15, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 210); // 0x015f000d
        retval = snd_hda_codec_read_check(codec, 0x15, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 211); // 0x015f0009
        retval = snd_hda_codec_read_check(codec, 0x15, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 212); // 0x015f000e
        retval = snd_hda_codec_read_check(codec, 0x15, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000037, 213); // 0x015f0200
        retval = snd_hda_codec_read_check(codec, 0x16, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 215); // 0x016f0005
        retval = snd_hda_codec_read_check(codec, 0x16, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 216); // 0x016f0009
        retval = snd_hda_codec_read_check(codec, 0x16, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 217); // 0x016f000f
        retval = snd_hda_codec_read_check(codec, 0x16, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 218); // 0x016f000a
        retval = snd_hda_codec_read_check(codec, 0x16, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 219); // 0x016f000b
        retval = snd_hda_codec_read_check(codec, 0x16, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 220); // 0x016f0012
        retval = snd_hda_codec_read_check(codec, 0x16, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 221); // 0x016f000d
        retval = snd_hda_codec_read_check(codec, 0x16, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 222); // 0x016f0009
        retval = snd_hda_codec_read_check(codec, 0x16, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 223); // 0x016f000e
        retval = snd_hda_codec_read_check(codec, 0x16, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000038, 224); // 0x016f0200
        retval = snd_hda_codec_read_check(codec, 0x17, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 226); // 0x017f0005
        retval = snd_hda_codec_read_check(codec, 0x17, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 227); // 0x017f0009
        retval = snd_hda_codec_read_check(codec, 0x17, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 228); // 0x017f000f
        retval = snd_hda_codec_read_check(codec, 0x17, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 229); // 0x017f000a
        retval = snd_hda_codec_read_check(codec, 0x17, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 230); // 0x017f000b
        retval = snd_hda_codec_read_check(codec, 0x17, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 231); // 0x017f0012
        retval = snd_hda_codec_read_check(codec, 0x17, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 232); // 0x017f000d
        retval = snd_hda_codec_read_check(codec, 0x17, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 233); // 0x017f0009
        retval = snd_hda_codec_read_check(codec, 0x17, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 234); // 0x017f000e
        retval = snd_hda_codec_read_check(codec, 0x17, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000039, 235); // 0x017f0200
        retval = snd_hda_codec_read_check(codec, 0x18, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 237); // 0x018f0005
        retval = snd_hda_codec_read_check(codec, 0x18, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 238); // 0x018f0009
        retval = snd_hda_codec_read_check(codec, 0x18, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 239); // 0x018f000f
        retval = snd_hda_codec_read_check(codec, 0x18, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 240); // 0x018f000a
        retval = snd_hda_codec_read_check(codec, 0x18, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 241); // 0x018f000b
        retval = snd_hda_codec_read_check(codec, 0x18, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 242); // 0x018f0012
        retval = snd_hda_codec_read_check(codec, 0x18, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 243); // 0x018f000d
        retval = snd_hda_codec_read_check(codec, 0x18, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 244); // 0x018f0009
        retval = snd_hda_codec_read_check(codec, 0x18, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 245); // 0x018f000e
        retval = snd_hda_codec_read_check(codec, 0x18, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000003a, 246); // 0x018f0200
        retval = snd_hda_codec_read_check(codec, 0x19, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 248); // 0x019f0005
        retval = snd_hda_codec_read_check(codec, 0x19, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 249); // 0x019f0009
        retval = snd_hda_codec_read_check(codec, 0x19, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 250); // 0x019f000f
        retval = snd_hda_codec_read_check(codec, 0x19, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 251); // 0x019f000a
        retval = snd_hda_codec_read_check(codec, 0x19, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 252); // 0x019f000b
        retval = snd_hda_codec_read_check(codec, 0x19, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 253); // 0x019f0012
        retval = snd_hda_codec_read_check(codec, 0x19, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 254); // 0x019f000d
        retval = snd_hda_codec_read_check(codec, 0x19, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 255); // 0x019f0009
        retval = snd_hda_codec_read_check(codec, 0x19, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 256); // 0x019f000e
        retval = snd_hda_codec_read_check(codec, 0x19, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000003b, 257); // 0x019f0200
        retval = snd_hda_codec_read_check(codec, 0x1a, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 259); // 0x01af0005
        retval = snd_hda_codec_read_check(codec, 0x1a, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 260); // 0x01af0009
        retval = snd_hda_codec_read_check(codec, 0x1a, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 261); // 0x01af000f
        retval = snd_hda_codec_read_check(codec, 0x1a, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 262); // 0x01af000a
        retval = snd_hda_codec_read_check(codec, 0x1a, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 263); // 0x01af000b
        retval = snd_hda_codec_read_check(codec, 0x1a, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 264); // 0x01af0012
        retval = snd_hda_codec_read_check(codec, 0x1a, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 265); // 0x01af000d
        retval = snd_hda_codec_read_check(codec, 0x1a, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 266); // 0x01af0009
        retval = snd_hda_codec_read_check(codec, 0x1a, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 267); // 0x01af000e
        retval = snd_hda_codec_read_check(codec, 0x1a, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000003c, 268); // 0x01af0200
        retval = snd_hda_codec_read_check(codec, 0x1b, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 270); // 0x01bf0005
        retval = snd_hda_codec_read_check(codec, 0x1b, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 271); // 0x01bf0009
        retval = snd_hda_codec_read_check(codec, 0x1b, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 272); // 0x01bf000f
        retval = snd_hda_codec_read_check(codec, 0x1b, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 273); // 0x01bf000a
        retval = snd_hda_codec_read_check(codec, 0x1b, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 274); // 0x01bf000b
        retval = snd_hda_codec_read_check(codec, 0x1b, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 275); // 0x01bf0012
        retval = snd_hda_codec_read_check(codec, 0x1b, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 276); // 0x01bf000d
        retval = snd_hda_codec_read_check(codec, 0x1b, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 277); // 0x01bf0009
        retval = snd_hda_codec_read_check(codec, 0x1b, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 278); // 0x01bf000e
        retval = snd_hda_codec_read_check(codec, 0x1b, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000003d, 279); // 0x01bf0200
        retval = snd_hda_codec_read_check(codec, 0x1c, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 281); // 0x01cf0005
        retval = snd_hda_codec_read_check(codec, 0x1c, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 282); // 0x01cf0009
        retval = snd_hda_codec_read_check(codec, 0x1c, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 283); // 0x01cf000f
        retval = snd_hda_codec_read_check(codec, 0x1c, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 284); // 0x01cf000a
        retval = snd_hda_codec_read_check(codec, 0x1c, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 285); // 0x01cf000b
        retval = snd_hda_codec_read_check(codec, 0x1c, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 286); // 0x01cf0012
        retval = snd_hda_codec_read_check(codec, 0x1c, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 287); // 0x01cf000d
        retval = snd_hda_codec_read_check(codec, 0x1c, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 288); // 0x01cf0009
        retval = snd_hda_codec_read_check(codec, 0x1c, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 289); // 0x01cf000e
        retval = snd_hda_codec_read_check(codec, 0x1c, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000003e, 290); // 0x01cf0200
        retval = snd_hda_codec_read_check(codec, 0x1d, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 292); // 0x01df0005
        retval = snd_hda_codec_read_check(codec, 0x1d, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 293); // 0x01df0009
        retval = snd_hda_codec_read_check(codec, 0x1d, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 294); // 0x01df000f
        retval = snd_hda_codec_read_check(codec, 0x1d, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 295); // 0x01df000a
        retval = snd_hda_codec_read_check(codec, 0x1d, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 296); // 0x01df000b
        retval = snd_hda_codec_read_check(codec, 0x1d, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 297); // 0x01df0012
        retval = snd_hda_codec_read_check(codec, 0x1d, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 298); // 0x01df000d
        retval = snd_hda_codec_read_check(codec, 0x1d, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 299); // 0x01df0009
        retval = snd_hda_codec_read_check(codec, 0x1d, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 300); // 0x01df000e
        retval = snd_hda_codec_read_check(codec, 0x1d, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000003f, 301); // 0x01df0200
        retval = snd_hda_codec_read_check(codec, 0x1e, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 303); // 0x01ef0005
        retval = snd_hda_codec_read_check(codec, 0x1e, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 304); // 0x01ef0009
        retval = snd_hda_codec_read_check(codec, 0x1e, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 305); // 0x01ef000f
        retval = snd_hda_codec_read_check(codec, 0x1e, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 306); // 0x01ef000a
        retval = snd_hda_codec_read_check(codec, 0x1e, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 307); // 0x01ef000b
        retval = snd_hda_codec_read_check(codec, 0x1e, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 308); // 0x01ef0012
        retval = snd_hda_codec_read_check(codec, 0x1e, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 309); // 0x01ef000d
        retval = snd_hda_codec_read_check(codec, 0x1e, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 310); // 0x01ef0009
        retval = snd_hda_codec_read_check(codec, 0x1e, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 311); // 0x01ef000e
        retval = snd_hda_codec_read_check(codec, 0x1e, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000040, 312); // 0x01ef0200
        retval = snd_hda_codec_read_check(codec, 0x1f, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 314); // 0x01ff0005
        retval = snd_hda_codec_read_check(codec, 0x1f, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 315); // 0x01ff0009
        retval = snd_hda_codec_read_check(codec, 0x1f, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 316); // 0x01ff000f
        retval = snd_hda_codec_read_check(codec, 0x1f, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 317); // 0x01ff000a
        retval = snd_hda_codec_read_check(codec, 0x1f, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 318); // 0x01ff000b
        retval = snd_hda_codec_read_check(codec, 0x1f, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 319); // 0x01ff0012
        retval = snd_hda_codec_read_check(codec, 0x1f, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 320); // 0x01ff000d
        retval = snd_hda_codec_read_check(codec, 0x1f, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 321); // 0x01ff0009
        retval = snd_hda_codec_read_check(codec, 0x1f, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 322); // 0x01ff000e
        retval = snd_hda_codec_read_check(codec, 0x1f, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000041, 323); // 0x01ff0200
        retval = snd_hda_codec_read_check(codec, 0x20, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 325); // 0x020f0005
        retval = snd_hda_codec_read_check(codec, 0x20, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 326); // 0x020f0009
        retval = snd_hda_codec_read_check(codec, 0x20, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 327); // 0x020f000f
        retval = snd_hda_codec_read_check(codec, 0x20, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 328); // 0x020f000a
        retval = snd_hda_codec_read_check(codec, 0x20, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 329); // 0x020f000b
        retval = snd_hda_codec_read_check(codec, 0x20, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 330); // 0x020f0012
        retval = snd_hda_codec_read_check(codec, 0x20, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 331); // 0x020f000d
        retval = snd_hda_codec_read_check(codec, 0x20, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 332); // 0x020f0009
        retval = snd_hda_codec_read_check(codec, 0x20, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 333); // 0x020f000e
        retval = snd_hda_codec_read_check(codec, 0x20, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000042, 334); // 0x020f0200
        retval = snd_hda_codec_read_check(codec, 0x21, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 336); // 0x021f0005
        retval = snd_hda_codec_read_check(codec, 0x21, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 337); // 0x021f0009
        retval = snd_hda_codec_read_check(codec, 0x21, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 338); // 0x021f000f
        retval = snd_hda_codec_read_check(codec, 0x21, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 339); // 0x021f000a
        retval = snd_hda_codec_read_check(codec, 0x21, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 340); // 0x021f000b
        retval = snd_hda_codec_read_check(codec, 0x21, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 341); // 0x021f0012
        retval = snd_hda_codec_read_check(codec, 0x21, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 342); // 0x021f000d
        retval = snd_hda_codec_read_check(codec, 0x21, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00160101, 343); // 0x021f0009
        retval = snd_hda_codec_read_check(codec, 0x21, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 344); // 0x021f000e
        retval = snd_hda_codec_read_check(codec, 0x21, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000043, 345); // 0x021f0200
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 347); // 0x022f0005
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x00000009, 0x0018051b, 348); // 0x022f0009
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x80000009, 349); // 0x022f000f
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x001e01f5, 350); // 0x022f000a
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000001, 351); // 0x022f000b
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 352); // 0x022f0012
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x80033f33, 353); // 0x022f000d
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x00000009, 0x0018051b, 354); // 0x022f0009

        hda_set_node_power_state(codec, 0x22, AC_PWRST_D0);

        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x001e01f5, 356); // 0x022f000a
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000001, 357); // 0x022f000b
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x80033f33, 358); // 0x022f000d
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 359); // 0x022f000e
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000044, 360); // 0x022f0200
        retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x80000009, 361); // 0x022f000f

        hda_set_node_power_state(codec, 0x22, AC_PWRST_D3);

        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 364); // 0x023f0005
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x00000009, 0x0018051b, 365); // 0x023f0009
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x80000009, 366); // 0x023f000f
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x001e01f5, 367); // 0x023f000a
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000001, 368); // 0x023f000b
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 369); // 0x023f0012
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x80033f33, 370); // 0x023f000d
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x00000009, 0x0018051b, 371); // 0x023f0009

        hda_set_node_power_state(codec, 0x23, AC_PWRST_D0);

        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x001e01f5, 373); // 0x023f000a
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000001, 374); // 0x023f000b
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x80033f33, 375); // 0x023f000d
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 376); // 0x023f000e
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000045, 377); // 0x023f0200
        retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x80000009, 378); // 0x023f000f

        hda_set_node_power_state(codec, 0x23, AC_PWRST_D3);

        retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 381); // 0x024f0005
        retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 382); // 0x024f0009
        retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 383); // 0x024f000f
        retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 384); // 0x024f0012
        retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 385); // 0x024f000d
        retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 386); // 0x024f0009
        retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x90100110, 387); // 0x024f1c00
        retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 388); // 0x024f000c
        retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 389); // 0x024f000e
        retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000002, 390); // 0x024f0200
        retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 391); // 0x024f0700
        snd_hda_codec_write(codec, 0x24, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02470700

        retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 394); // 0x025f0005
        retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 395); // 0x025f0009
        retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 396); // 0x025f000f
        retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 397); // 0x025f0012
        retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 398); // 0x025f000d
        retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 399); // 0x025f0009
        retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x90100111, 400); // 0x025f1c00
        retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 401); // 0x025f000c
        retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 402); // 0x025f000e
        retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000003, 403); // 0x025f0200
        retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 404); // 0x025f0700
        snd_hda_codec_write(codec, 0x25, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02570700

        retval = snd_hda_codec_read_check(codec, 0x26, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 407); // 0x026f0005
        retval = snd_hda_codec_read_check(codec, 0x26, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 408); // 0x026f0009
        retval = snd_hda_codec_read_check(codec, 0x26, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 409); // 0x026f000f
        retval = snd_hda_codec_read_check(codec, 0x26, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 410); // 0x026f0012
        retval = snd_hda_codec_read_check(codec, 0x26, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 411); // 0x026f000d
        retval = snd_hda_codec_read_check(codec, 0x26, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 412); // 0x026f0009
        retval = snd_hda_codec_read_check(codec, 0x26, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 413); // 0x026f1c00
        retval = snd_hda_codec_read_check(codec, 0x26, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 414); // 0x026f000c
        retval = snd_hda_codec_read_check(codec, 0x26, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 415); // 0x026f000e
        retval = snd_hda_codec_read_check(codec, 0x26, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000004, 416); // 0x026f0200
        retval = snd_hda_codec_read_check(codec, 0x26, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 417); // 0x026f0700
        snd_hda_codec_write(codec, 0x26, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02670700

        retval = snd_hda_codec_read_check(codec, 0x27, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 420); // 0x027f0005
        retval = snd_hda_codec_read_check(codec, 0x27, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 421); // 0x027f0009
        retval = snd_hda_codec_read_check(codec, 0x27, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 422); // 0x027f000f
        retval = snd_hda_codec_read_check(codec, 0x27, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 423); // 0x027f0012
        retval = snd_hda_codec_read_check(codec, 0x27, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 424); // 0x027f000d
        retval = snd_hda_codec_read_check(codec, 0x27, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 425); // 0x027f0009
        retval = snd_hda_codec_read_check(codec, 0x27, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 426); // 0x027f1c00
        retval = snd_hda_codec_read_check(codec, 0x27, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 427); // 0x027f000c
        retval = snd_hda_codec_read_check(codec, 0x27, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 428); // 0x027f000e
        retval = snd_hda_codec_read_check(codec, 0x27, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000005, 429); // 0x027f0200
        retval = snd_hda_codec_read_check(codec, 0x27, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 430); // 0x027f0700
        snd_hda_codec_write(codec, 0x27, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02770700

        retval = snd_hda_codec_read_check(codec, 0x28, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 433); // 0x028f0005
        retval = snd_hda_codec_read_check(codec, 0x28, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 434); // 0x028f0009
        retval = snd_hda_codec_read_check(codec, 0x28, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 435); // 0x028f000f
        retval = snd_hda_codec_read_check(codec, 0x28, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 436); // 0x028f0012
        retval = snd_hda_codec_read_check(codec, 0x28, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 437); // 0x028f000d
        retval = snd_hda_codec_read_check(codec, 0x28, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 438); // 0x028f0009
        retval = snd_hda_codec_read_check(codec, 0x28, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 439); // 0x028f1c00
        retval = snd_hda_codec_read_check(codec, 0x28, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 440); // 0x028f000c
        retval = snd_hda_codec_read_check(codec, 0x28, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 441); // 0x028f000e
        retval = snd_hda_codec_read_check(codec, 0x28, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000006, 442); // 0x028f0200
        retval = snd_hda_codec_read_check(codec, 0x28, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 443); // 0x028f0700
        snd_hda_codec_write(codec, 0x28, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02870700

        retval = snd_hda_codec_read_check(codec, 0x29, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 446); // 0x029f0005
        retval = snd_hda_codec_read_check(codec, 0x29, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 447); // 0x029f0009
        retval = snd_hda_codec_read_check(codec, 0x29, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 448); // 0x029f000f
        retval = snd_hda_codec_read_check(codec, 0x29, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 449); // 0x029f0012
        retval = snd_hda_codec_read_check(codec, 0x29, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 450); // 0x029f000d
        retval = snd_hda_codec_read_check(codec, 0x29, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 451); // 0x029f0009
        retval = snd_hda_codec_read_check(codec, 0x29, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 452); // 0x029f1c00
        retval = snd_hda_codec_read_check(codec, 0x29, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 453); // 0x029f000c
        retval = snd_hda_codec_read_check(codec, 0x29, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 454); // 0x029f000e
        retval = snd_hda_codec_read_check(codec, 0x29, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000007, 455); // 0x029f0200
        retval = snd_hda_codec_read_check(codec, 0x29, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 456); // 0x029f0700
        snd_hda_codec_write(codec, 0x29, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02970700

        retval = snd_hda_codec_read_check(codec, 0x2a, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 459); // 0x02af0005
        retval = snd_hda_codec_read_check(codec, 0x2a, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 460); // 0x02af0009
        retval = snd_hda_codec_read_check(codec, 0x2a, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 461); // 0x02af000f
        retval = snd_hda_codec_read_check(codec, 0x2a, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 462); // 0x02af0012
        retval = snd_hda_codec_read_check(codec, 0x2a, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 463); // 0x02af000d
        retval = snd_hda_codec_read_check(codec, 0x2a, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 464); // 0x02af0009
        retval = snd_hda_codec_read_check(codec, 0x2a, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 465); // 0x02af1c00
        retval = snd_hda_codec_read_check(codec, 0x2a, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 466); // 0x02af000c
        retval = snd_hda_codec_read_check(codec, 0x2a, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 467); // 0x02af000e
        retval = snd_hda_codec_read_check(codec, 0x2a, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000008, 468); // 0x02af0200
        retval = snd_hda_codec_read_check(codec, 0x2a, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 469); // 0x02af0700
        snd_hda_codec_write(codec, 0x2a, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02a70700

        retval = snd_hda_codec_read_check(codec, 0x2b, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 472); // 0x02bf0005
        retval = snd_hda_codec_read_check(codec, 0x2b, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 473); // 0x02bf0009
        retval = snd_hda_codec_read_check(codec, 0x2b, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 474); // 0x02bf000f
        retval = snd_hda_codec_read_check(codec, 0x2b, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 475); // 0x02bf0012
        retval = snd_hda_codec_read_check(codec, 0x2b, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 476); // 0x02bf000d
        retval = snd_hda_codec_read_check(codec, 0x2b, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 477); // 0x02bf0009
        retval = snd_hda_codec_read_check(codec, 0x2b, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 478); // 0x02bf1c00
        retval = snd_hda_codec_read_check(codec, 0x2b, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 479); // 0x02bf000c
        retval = snd_hda_codec_read_check(codec, 0x2b, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 480); // 0x02bf000e
        retval = snd_hda_codec_read_check(codec, 0x2b, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000009, 481); // 0x02bf0200
        retval = snd_hda_codec_read_check(codec, 0x2b, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 482); // 0x02bf0700
        snd_hda_codec_write(codec, 0x2b, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02b70700

        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 485); // 0x02cf0005
        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 486); // 0x02cf0009
        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 487); // 0x02cf000f
        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 488); // 0x02cf0012
        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 489); // 0x02cf000d
        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 490); // 0x02cf0009
        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x002b4020, 491); // 0x02cf1c00
        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 492); // 0x02cf000c
        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 493); // 0x02cf000e
        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000000a, 494); // 0x02cf0200
        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 495); // 0x02cf0700
        snd_hda_codec_write(codec, 0x2c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02c70700

        retval = snd_hda_codec_read_check(codec, 0x2d, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 498); // 0x02df0005
        retval = snd_hda_codec_read_check(codec, 0x2d, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 499); // 0x02df0009
        retval = snd_hda_codec_read_check(codec, 0x2d, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 500); // 0x02df000f
        retval = snd_hda_codec_read_check(codec, 0x2d, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 501); // 0x02df0012
        retval = snd_hda_codec_read_check(codec, 0x2d, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 502); // 0x02df000d
        retval = snd_hda_codec_read_check(codec, 0x2d, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 503); // 0x02df0009
        retval = snd_hda_codec_read_check(codec, 0x2d, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 504); // 0x02df1c00
        retval = snd_hda_codec_read_check(codec, 0x2d, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 505); // 0x02df000c
        retval = snd_hda_codec_read_check(codec, 0x2d, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 506); // 0x02df000e
        retval = snd_hda_codec_read_check(codec, 0x2d, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000000b, 507); // 0x02df0200
        retval = snd_hda_codec_read_check(codec, 0x2d, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 508); // 0x02df0700
        snd_hda_codec_write(codec, 0x2d, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02d70700

        retval = snd_hda_codec_read_check(codec, 0x2e, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 511); // 0x02ef0005
        retval = snd_hda_codec_read_check(codec, 0x2e, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 512); // 0x02ef0009
        retval = snd_hda_codec_read_check(codec, 0x2e, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 513); // 0x02ef000f
        retval = snd_hda_codec_read_check(codec, 0x2e, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 514); // 0x02ef0012
        retval = snd_hda_codec_read_check(codec, 0x2e, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 515); // 0x02ef000d
        retval = snd_hda_codec_read_check(codec, 0x2e, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 516); // 0x02ef0009
        retval = snd_hda_codec_read_check(codec, 0x2e, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 517); // 0x02ef1c00
        retval = snd_hda_codec_read_check(codec, 0x2e, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 518); // 0x02ef000c
        retval = snd_hda_codec_read_check(codec, 0x2e, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 519); // 0x02ef000e
        retval = snd_hda_codec_read_check(codec, 0x2e, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000000c, 520); // 0x02ef0200
        retval = snd_hda_codec_read_check(codec, 0x2e, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 521); // 0x02ef0700
        snd_hda_codec_write(codec, 0x2e, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02e70700

        retval = snd_hda_codec_read_check(codec, 0x2f, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 524); // 0x02ff0005
        retval = snd_hda_codec_read_check(codec, 0x2f, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 525); // 0x02ff0009
        retval = snd_hda_codec_read_check(codec, 0x2f, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 526); // 0x02ff000f
        retval = snd_hda_codec_read_check(codec, 0x2f, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 527); // 0x02ff0012
        retval = snd_hda_codec_read_check(codec, 0x2f, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 528); // 0x02ff000d
        retval = snd_hda_codec_read_check(codec, 0x2f, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 529); // 0x02ff0009
        retval = snd_hda_codec_read_check(codec, 0x2f, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 530); // 0x02ff1c00
        retval = snd_hda_codec_read_check(codec, 0x2f, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 531); // 0x02ff000c
        retval = snd_hda_codec_read_check(codec, 0x2f, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 532); // 0x02ff000e
        retval = snd_hda_codec_read_check(codec, 0x2f, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000000d, 533); // 0x02ff0200
        retval = snd_hda_codec_read_check(codec, 0x2f, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 534); // 0x02ff0700
        snd_hda_codec_write(codec, 0x2f, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02f70700

        retval = snd_hda_codec_read_check(codec, 0x30, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 537); // 0x030f0005
        retval = snd_hda_codec_read_check(codec, 0x30, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 538); // 0x030f0009
        retval = snd_hda_codec_read_check(codec, 0x30, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 539); // 0x030f000f
        retval = snd_hda_codec_read_check(codec, 0x30, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 540); // 0x030f0012
        retval = snd_hda_codec_read_check(codec, 0x30, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 541); // 0x030f000d
        retval = snd_hda_codec_read_check(codec, 0x30, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 542); // 0x030f0009
        retval = snd_hda_codec_read_check(codec, 0x30, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 543); // 0x030f1c00
        retval = snd_hda_codec_read_check(codec, 0x30, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 544); // 0x030f000c
        retval = snd_hda_codec_read_check(codec, 0x30, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 545); // 0x030f000e
        retval = snd_hda_codec_read_check(codec, 0x30, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000000e, 546); // 0x030f0200
        retval = snd_hda_codec_read_check(codec, 0x30, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 547); // 0x030f0700
        snd_hda_codec_write(codec, 0x30, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03070700

        retval = snd_hda_codec_read_check(codec, 0x31, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 550); // 0x031f0005
        retval = snd_hda_codec_read_check(codec, 0x31, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 551); // 0x031f0009
        retval = snd_hda_codec_read_check(codec, 0x31, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 552); // 0x031f000f
        retval = snd_hda_codec_read_check(codec, 0x31, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 553); // 0x031f0012
        retval = snd_hda_codec_read_check(codec, 0x31, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 554); // 0x031f000d
        retval = snd_hda_codec_read_check(codec, 0x31, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 555); // 0x031f0009
        retval = snd_hda_codec_read_check(codec, 0x31, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 556); // 0x031f1c00
        retval = snd_hda_codec_read_check(codec, 0x31, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 557); // 0x031f000c
        retval = snd_hda_codec_read_check(codec, 0x31, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 558); // 0x031f000e
        retval = snd_hda_codec_read_check(codec, 0x31, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x0000000f, 559); // 0x031f0200
        retval = snd_hda_codec_read_check(codec, 0x31, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 560); // 0x031f0700
        snd_hda_codec_write(codec, 0x31, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03170700

        retval = snd_hda_codec_read_check(codec, 0x32, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 563); // 0x032f0005
        retval = snd_hda_codec_read_check(codec, 0x32, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 564); // 0x032f0009
        retval = snd_hda_codec_read_check(codec, 0x32, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 565); // 0x032f000f
        retval = snd_hda_codec_read_check(codec, 0x32, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 566); // 0x032f0012
        retval = snd_hda_codec_read_check(codec, 0x32, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 567); // 0x032f000d
        retval = snd_hda_codec_read_check(codec, 0x32, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 568); // 0x032f0009
        retval = snd_hda_codec_read_check(codec, 0x32, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 569); // 0x032f1c00
        retval = snd_hda_codec_read_check(codec, 0x32, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 570); // 0x032f000c
        retval = snd_hda_codec_read_check(codec, 0x32, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 571); // 0x032f000e
        retval = snd_hda_codec_read_check(codec, 0x32, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000010, 572); // 0x032f0200
        retval = snd_hda_codec_read_check(codec, 0x32, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 573); // 0x032f0700
        snd_hda_codec_write(codec, 0x32, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03270700

        retval = snd_hda_codec_read_check(codec, 0x33, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 576); // 0x033f0005
        retval = snd_hda_codec_read_check(codec, 0x33, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 577); // 0x033f0009
        retval = snd_hda_codec_read_check(codec, 0x33, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 578); // 0x033f000f
        retval = snd_hda_codec_read_check(codec, 0x33, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 579); // 0x033f0012
        retval = snd_hda_codec_read_check(codec, 0x33, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 580); // 0x033f000d
        retval = snd_hda_codec_read_check(codec, 0x33, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400101, 581); // 0x033f0009
        retval = snd_hda_codec_read_check(codec, 0x33, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 582); // 0x033f1c00
        retval = snd_hda_codec_read_check(codec, 0x33, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000010, 583); // 0x033f000c
        retval = snd_hda_codec_read_check(codec, 0x33, 0, AC_VERB_PARAMETERS, 0x0000000e, 0x00000001, 584); // 0x033f000e
        retval = snd_hda_codec_read_check(codec, 0x33, 0, AC_VERB_GET_CONNECT_LIST, 0x00000000, 0x00000011, 585); // 0x033f0200
        retval = snd_hda_codec_read_check(codec, 0x33, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 586); // 0x033f0700
        snd_hda_codec_write(codec, 0x33, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03370700

        retval = snd_hda_codec_read_check(codec, 0x34, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 589); // 0x034f0005
        retval = snd_hda_codec_read_check(codec, 0x34, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 590); // 0x034f0009
        retval = snd_hda_codec_read_check(codec, 0x34, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 591); // 0x034f000f
        retval = snd_hda_codec_read_check(codec, 0x34, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 592); // 0x034f0012
        retval = snd_hda_codec_read_check(codec, 0x34, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 593); // 0x034f000d
        retval = snd_hda_codec_read_check(codec, 0x34, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 594); // 0x034f0009
        retval = snd_hda_codec_read_check(codec, 0x34, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 595); // 0x034f1c00
        retval = snd_hda_codec_read_check(codec, 0x34, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 596); // 0x034f000c
        retval = snd_hda_codec_read_check(codec, 0x34, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 597); // 0x034f0700
        snd_hda_codec_write(codec, 0x34, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03470700

        retval = snd_hda_codec_read_check(codec, 0x35, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 600); // 0x035f0005
        retval = snd_hda_codec_read_check(codec, 0x35, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 601); // 0x035f0009
        retval = snd_hda_codec_read_check(codec, 0x35, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 602); // 0x035f000f
        retval = snd_hda_codec_read_check(codec, 0x35, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 603); // 0x035f0012
        retval = snd_hda_codec_read_check(codec, 0x35, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 604); // 0x035f000d
        retval = snd_hda_codec_read_check(codec, 0x35, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 605); // 0x035f0009
        retval = snd_hda_codec_read_check(codec, 0x35, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 606); // 0x035f1c00
        retval = snd_hda_codec_read_check(codec, 0x35, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 607); // 0x035f000c
        retval = snd_hda_codec_read_check(codec, 0x35, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 608); // 0x035f0700
        snd_hda_codec_write(codec, 0x35, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03570700

        retval = snd_hda_codec_read_check(codec, 0x36, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 611); // 0x036f0005
        retval = snd_hda_codec_read_check(codec, 0x36, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 612); // 0x036f0009
        retval = snd_hda_codec_read_check(codec, 0x36, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 613); // 0x036f000f
        retval = snd_hda_codec_read_check(codec, 0x36, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 614); // 0x036f0012
        retval = snd_hda_codec_read_check(codec, 0x36, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 615); // 0x036f000d
        retval = snd_hda_codec_read_check(codec, 0x36, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 616); // 0x036f0009
        retval = snd_hda_codec_read_check(codec, 0x36, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 617); // 0x036f1c00
        retval = snd_hda_codec_read_check(codec, 0x36, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 618); // 0x036f000c
        retval = snd_hda_codec_read_check(codec, 0x36, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 619); // 0x036f0700
        snd_hda_codec_write(codec, 0x36, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03670700

        retval = snd_hda_codec_read_check(codec, 0x37, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 622); // 0x037f0005
        retval = snd_hda_codec_read_check(codec, 0x37, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 623); // 0x037f0009
        retval = snd_hda_codec_read_check(codec, 0x37, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 624); // 0x037f000f
        retval = snd_hda_codec_read_check(codec, 0x37, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 625); // 0x037f0012
        retval = snd_hda_codec_read_check(codec, 0x37, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 626); // 0x037f000d
        retval = snd_hda_codec_read_check(codec, 0x37, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 627); // 0x037f0009
        retval = snd_hda_codec_read_check(codec, 0x37, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 628); // 0x037f1c00
        retval = snd_hda_codec_read_check(codec, 0x37, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 629); // 0x037f000c
        retval = snd_hda_codec_read_check(codec, 0x37, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 630); // 0x037f0700
        snd_hda_codec_write(codec, 0x37, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03770700

        retval = snd_hda_codec_read_check(codec, 0x38, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 633); // 0x038f0005
        retval = snd_hda_codec_read_check(codec, 0x38, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 634); // 0x038f0009
        retval = snd_hda_codec_read_check(codec, 0x38, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 635); // 0x038f000f
        retval = snd_hda_codec_read_check(codec, 0x38, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 636); // 0x038f0012
        retval = snd_hda_codec_read_check(codec, 0x38, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 637); // 0x038f000d
        retval = snd_hda_codec_read_check(codec, 0x38, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 638); // 0x038f0009
        retval = snd_hda_codec_read_check(codec, 0x38, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 639); // 0x038f1c00
        retval = snd_hda_codec_read_check(codec, 0x38, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 640); // 0x038f000c
        retval = snd_hda_codec_read_check(codec, 0x38, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 641); // 0x038f0700
        snd_hda_codec_write(codec, 0x38, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03870700

        retval = snd_hda_codec_read_check(codec, 0x39, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 644); // 0x039f0005
        retval = snd_hda_codec_read_check(codec, 0x39, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 645); // 0x039f0009
        retval = snd_hda_codec_read_check(codec, 0x39, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 646); // 0x039f000f
        retval = snd_hda_codec_read_check(codec, 0x39, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 647); // 0x039f0012
        retval = snd_hda_codec_read_check(codec, 0x39, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 648); // 0x039f000d
        retval = snd_hda_codec_read_check(codec, 0x39, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 649); // 0x039f0009
        retval = snd_hda_codec_read_check(codec, 0x39, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 650); // 0x039f1c00
        retval = snd_hda_codec_read_check(codec, 0x39, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 651); // 0x039f000c
        retval = snd_hda_codec_read_check(codec, 0x39, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 652); // 0x039f0700
        snd_hda_codec_write(codec, 0x39, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03970700

        retval = snd_hda_codec_read_check(codec, 0x3a, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 655); // 0x03af0005
        retval = snd_hda_codec_read_check(codec, 0x3a, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 656); // 0x03af0009
        retval = snd_hda_codec_read_check(codec, 0x3a, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 657); // 0x03af000f
        retval = snd_hda_codec_read_check(codec, 0x3a, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 658); // 0x03af0012
        retval = snd_hda_codec_read_check(codec, 0x3a, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 659); // 0x03af000d
        retval = snd_hda_codec_read_check(codec, 0x3a, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 660); // 0x03af0009
        retval = snd_hda_codec_read_check(codec, 0x3a, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 661); // 0x03af1c00
        retval = snd_hda_codec_read_check(codec, 0x3a, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 662); // 0x03af000c
        retval = snd_hda_codec_read_check(codec, 0x3a, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 663); // 0x03af0700
        snd_hda_codec_write(codec, 0x3a, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03a70700

        retval = snd_hda_codec_read_check(codec, 0x3b, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 666); // 0x03bf0005
        retval = snd_hda_codec_read_check(codec, 0x3b, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 667); // 0x03bf0009
        retval = snd_hda_codec_read_check(codec, 0x3b, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 668); // 0x03bf000f
        retval = snd_hda_codec_read_check(codec, 0x3b, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 669); // 0x03bf0012
        retval = snd_hda_codec_read_check(codec, 0x3b, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 670); // 0x03bf000d
        retval = snd_hda_codec_read_check(codec, 0x3b, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 671); // 0x03bf0009
        retval = snd_hda_codec_read_check(codec, 0x3b, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 672); // 0x03bf1c00
        retval = snd_hda_codec_read_check(codec, 0x3b, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 673); // 0x03bf000c
        retval = snd_hda_codec_read_check(codec, 0x3b, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 674); // 0x03bf0700
        snd_hda_codec_write(codec, 0x3b, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03b70700

        retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 677); // 0x03cf0005
        retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 678); // 0x03cf0009
        retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 679); // 0x03cf000f
        retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 680); // 0x03cf0012
        retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 681); // 0x03cf000d
        retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 682); // 0x03cf0009
        retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x00ab9030, 683); // 0x03cf1c00
        retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 684); // 0x03cf000c
        retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 685); // 0x03cf0700
        snd_hda_codec_write(codec, 0x3c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03c70700

        retval = snd_hda_codec_read_check(codec, 0x3d, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 688); // 0x03df0005
        retval = snd_hda_codec_read_check(codec, 0x3d, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 689); // 0x03df0009
        retval = snd_hda_codec_read_check(codec, 0x3d, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 690); // 0x03df000f
        retval = snd_hda_codec_read_check(codec, 0x3d, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 691); // 0x03df0012
        retval = snd_hda_codec_read_check(codec, 0x3d, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 692); // 0x03df000d
        retval = snd_hda_codec_read_check(codec, 0x3d, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 693); // 0x03df0009
        retval = snd_hda_codec_read_check(codec, 0x3d, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 694); // 0x03df1c00
        retval = snd_hda_codec_read_check(codec, 0x3d, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 695); // 0x03df000c
        retval = snd_hda_codec_read_check(codec, 0x3d, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 696); // 0x03df0700
        snd_hda_codec_write(codec, 0x3d, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03d70700

        retval = snd_hda_codec_read_check(codec, 0x3e, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 699); // 0x03ef0005
        retval = snd_hda_codec_read_check(codec, 0x3e, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 700); // 0x03ef0009
        retval = snd_hda_codec_read_check(codec, 0x3e, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 701); // 0x03ef000f
        retval = snd_hda_codec_read_check(codec, 0x3e, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 702); // 0x03ef0012
        retval = snd_hda_codec_read_check(codec, 0x3e, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 703); // 0x03ef000d
        retval = snd_hda_codec_read_check(codec, 0x3e, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 704); // 0x03ef0009
        retval = snd_hda_codec_read_check(codec, 0x3e, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 705); // 0x03ef1c00
        retval = snd_hda_codec_read_check(codec, 0x3e, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 706); // 0x03ef000c
        retval = snd_hda_codec_read_check(codec, 0x3e, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 707); // 0x03ef0700
        snd_hda_codec_write(codec, 0x3e, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03e70700

        retval = snd_hda_codec_read_check(codec, 0x3f, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 710); // 0x03ff0005
        retval = snd_hda_codec_read_check(codec, 0x3f, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 711); // 0x03ff0009
        retval = snd_hda_codec_read_check(codec, 0x3f, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 712); // 0x03ff000f
        retval = snd_hda_codec_read_check(codec, 0x3f, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 713); // 0x03ff0012
        retval = snd_hda_codec_read_check(codec, 0x3f, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 714); // 0x03ff000d
        retval = snd_hda_codec_read_check(codec, 0x3f, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 715); // 0x03ff0009
        retval = snd_hda_codec_read_check(codec, 0x3f, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 716); // 0x03ff1c00
        retval = snd_hda_codec_read_check(codec, 0x3f, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 717); // 0x03ff000c
        retval = snd_hda_codec_read_check(codec, 0x3f, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 718); // 0x03ff0700
        snd_hda_codec_write(codec, 0x3f, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03f70700

        retval = snd_hda_codec_read_check(codec, 0x40, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 721); // 0x040f0005
        retval = snd_hda_codec_read_check(codec, 0x40, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 722); // 0x040f0009
        retval = snd_hda_codec_read_check(codec, 0x40, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 723); // 0x040f000f
        retval = snd_hda_codec_read_check(codec, 0x40, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 724); // 0x040f0012
        retval = snd_hda_codec_read_check(codec, 0x40, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 725); // 0x040f000d
        retval = snd_hda_codec_read_check(codec, 0x40, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 726); // 0x040f0009
        retval = snd_hda_codec_read_check(codec, 0x40, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 727); // 0x040f1c00
        retval = snd_hda_codec_read_check(codec, 0x40, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 728); // 0x040f000c
        retval = snd_hda_codec_read_check(codec, 0x40, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 729); // 0x040f0700
        snd_hda_codec_write(codec, 0x40, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x04070700

        retval = snd_hda_codec_read_check(codec, 0x41, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 732); // 0x041f0005
        retval = snd_hda_codec_read_check(codec, 0x41, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 733); // 0x041f0009
        retval = snd_hda_codec_read_check(codec, 0x41, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 734); // 0x041f000f
        retval = snd_hda_codec_read_check(codec, 0x41, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 735); // 0x041f0012
        retval = snd_hda_codec_read_check(codec, 0x41, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 736); // 0x041f000d
        retval = snd_hda_codec_read_check(codec, 0x41, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 737); // 0x041f0009
        retval = snd_hda_codec_read_check(codec, 0x41, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 738); // 0x041f1c00
        retval = snd_hda_codec_read_check(codec, 0x41, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 739); // 0x041f000c
        retval = snd_hda_codec_read_check(codec, 0x41, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 740); // 0x041f0700
        snd_hda_codec_write(codec, 0x41, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x04170700

        retval = snd_hda_codec_read_check(codec, 0x42, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 743); // 0x042f0005
        retval = snd_hda_codec_read_check(codec, 0x42, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 744); // 0x042f0009
        retval = snd_hda_codec_read_check(codec, 0x42, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 745); // 0x042f000f
        retval = snd_hda_codec_read_check(codec, 0x42, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 746); // 0x042f0012
        retval = snd_hda_codec_read_check(codec, 0x42, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 747); // 0x042f000d
        retval = snd_hda_codec_read_check(codec, 0x42, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 748); // 0x042f0009
        retval = snd_hda_codec_read_check(codec, 0x42, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 749); // 0x042f1c00
        retval = snd_hda_codec_read_check(codec, 0x42, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 750); // 0x042f000c
        retval = snd_hda_codec_read_check(codec, 0x42, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 751); // 0x042f0700
        snd_hda_codec_write(codec, 0x42, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x04270700

        retval = snd_hda_codec_read_check(codec, 0x43, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 754); // 0x043f0005
        retval = snd_hda_codec_read_check(codec, 0x43, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 755); // 0x043f0009
        retval = snd_hda_codec_read_check(codec, 0x43, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 756); // 0x043f000f
        retval = snd_hda_codec_read_check(codec, 0x43, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 757); // 0x043f0012
        retval = snd_hda_codec_read_check(codec, 0x43, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 758); // 0x043f000d
        retval = snd_hda_codec_read_check(codec, 0x43, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00400001, 759); // 0x043f0009
        retval = snd_hda_codec_read_check(codec, 0x43, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 760); // 0x043f1c00
        retval = snd_hda_codec_read_check(codec, 0x43, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 761); // 0x043f000c
        retval = snd_hda_codec_read_check(codec, 0x43, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 762); // 0x043f0700
        snd_hda_codec_write(codec, 0x43, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x04370700

        retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 765); // 0x044f0005
        retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_PARAMETERS, 0x00000009, 0x0040000b, 766); // 0x044f0009
        retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 767); // 0x044f000f
        retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 768); // 0x044f0012
        retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00270200, 769); // 0x044f000d
        retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_PARAMETERS, 0x00000009, 0x0040000b, 770); // 0x044f0009
        retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0xa0a60100, 771); // 0x044f1c00
        retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 772); // 0x044f000c
        retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00270200, 773); // 0x044f000d
        retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 774); // 0x044f0700
        snd_hda_codec_write(codec, 0x44, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x04470700

        retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 777); // 0x045f0005
        retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_PARAMETERS, 0x00000009, 0x0040000b, 778); // 0x045f0009
        retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 779); // 0x045f000f
        retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 780); // 0x045f0012
        retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00270200, 781); // 0x045f000d
        retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_PARAMETERS, 0x00000009, 0x0040000b, 782); // 0x045f0009
        retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_GET_CONFIG_DEFAULT, 0x00000000, 0x400000f0, 783); // 0x045f1c00
        retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_PARAMETERS, 0x0000000c, 0x00000020, 784); // 0x045f000c
        retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00270200, 785); // 0x045f000d
        retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 786); // 0x045f0700
        snd_hda_codec_write(codec, 0x45, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x04570700

        retval = snd_hda_codec_read_check(codec, 0x46, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 789); // 0x046f0005
        retval = snd_hda_codec_read_check(codec, 0x46, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00700200, 790); // 0x046f0009
        retval = snd_hda_codec_read_check(codec, 0x46, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 791); // 0x046f000f
        retval = snd_hda_codec_read_check(codec, 0x46, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 792); // 0x046f0012
        retval = snd_hda_codec_read_check(codec, 0x46, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 793); // 0x046f000d
        retval = snd_hda_codec_read_check(codec, 0x46, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00700200, 794); // 0x046f0009

        snd_hda_codec_write(codec, 0x46, 0, AC_VERB_SET_BEEP_CONTROL, 0x00000000); // 0x04670a00

}

static void read_vendor_node(struct hda_codec *codec)
{
        int retval;

        // I think this is also part of the node init loop

        // this may involve calls to AppleHDAWidgetCS8409::initForNodeID for each node
        // and AppleHDAWidget::initForNodeID(unsigned short, OSObject*, OSObject*)  for each node

        retval = snd_hda_codec_read_check(codec, CS8409_VENDOR_NID, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 797); // 0x047f0005
        retval = snd_hda_codec_read_check(codec, CS8409_VENDOR_NID, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00f002c1, 798); // 0x047f0009

        // new addition June 2019
        retval = snd_hda_codec_read_check(codec, CS8409_VENDOR_NID, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 799); // 0x047f000f
        retval = snd_hda_codec_read_check(codec, CS8409_VENDOR_NID, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 800); // 0x047f0012
        retval = snd_hda_codec_read_check(codec, CS8409_VENDOR_NID, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 801); // 0x047f000d

        retval = snd_hda_codec_read_check(codec, CS8409_VENDOR_NID, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00f002c1, 802); // 0x047f0009

}

static void read_coefs_all(struct hda_codec *codec);

static void init_read_coefs(struct hda_codec *codec)
{

        int retval;


        // in AppleHDAWidget::initForNodeID(unsigned short, OSObject*, OSObject*)

        // get number of coefs in bits 15:8 - here 0x0000ff00 ie 255
        retval = snd_hda_codec_read_check(codec, CS8409_VENDOR_NID, 0, AC_VERB_PARAMETERS, 0x00000010, 0x0000ff00, 803); // 0x047f0010


        // this is after the read_all_nodes loop

        read_coefs_all(codec);


}

static void read_coefs_all(struct hda_codec *codec)
{

        // leave these in as check of state

        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0000, 0x0000, 0x00009008, 804 ); //   coef read 804
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0001, 0x0000, 0x00000000, 808 ); //   coef read 808
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0002, 0x0000, 0x00000080, 812 ); //   coef read 812
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0003, 0x0000, 0x0000801f, 816 ); //   coef read 816
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0004, 0x0000, 0x0000083f, 820 ); //   coef read 820
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0005, 0x0000, 0x00000000, 824 ); //   coef read 824
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0006, 0x0000, 0x00008000, 828 ); //   coef read 828
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0007, 0x0000, 0x000028ff, 832 ); //   coef read 832
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0008, 0x0000, 0x00000000, 836 ); //   coef read 836
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0009, 0x0000, 0x00000013, 840 ); //   coef read 840
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x000a, 0x0000, 0x00000000, 844 ); //   coef read 844
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x000b, 0x0000, 0x00000000, 848 ); //   coef read 848
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x000c, 0x0000, 0x0000cccc, 852 ); //   coef read 852
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x000d, 0x0000, 0x0000cccc, 856 ); //   coef read 856
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x000e, 0x0000, 0x00000000, 860 ); //   coef read 860
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x000f, 0x0000, 0x0000aaaa, 864 ); //   coef read 864
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0010, 0x0000, 0x0000cccc, 868 ); //   coef read 868
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0011, 0x0000, 0x00000000, 872 ); //   coef read 872
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0012, 0x0000, 0x0000cccc, 876 ); //   coef read 876
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0013, 0x0000, 0x0000cccc, 880 ); //   coef read 880
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0014, 0x0000, 0x00000000, 884 ); //   coef read 884
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0015, 0x0000, 0x0000aaaa, 888 ); //   coef read 888
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0016, 0x0000, 0x0000cccc, 892 ); //   coef read 892
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0017, 0x0000, 0x00000000, 896 ); //   coef read 896
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0018, 0x0000, 0x00000000, 900 ); //   coef read 900
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0019, 0x0000, 0x00000400, 904 ); //   coef read 904
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001a, 0x0000, 0x00000420, 908 ); //   coef read 908
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001b, 0x0000, 0x00008c20, 912 ); //   coef read 912
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001c, 0x0000, 0x00008000, 916 ); //   coef read 916
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001d, 0x0000, 0x00008c40, 920 ); //   coef read 920
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001e, 0x0000, 0x00008000, 924 ); //   coef read 924
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001f, 0x0000, 0x00008c60, 928 ); //   coef read 928
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0020, 0x0000, 0x00008000, 932 ); //   coef read 932
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0021, 0x0000, 0x00008000, 936 ); //   coef read 936
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0022, 0x0000, 0x00008000, 940 ); //   coef read 940
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0023, 0x0000, 0x00008000, 944 ); //   coef read 944
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0024, 0x0000, 0x00008000, 948 ); //   coef read 948
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0025, 0x0000, 0x00008000, 952 ); //   coef read 952
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0026, 0x0000, 0x00008000, 956 ); //   coef read 956
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0027, 0x0000, 0x00008000, 960 ); //   coef read 960
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0028, 0x0000, 0x00008000, 964 ); //   coef read 964
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0029, 0x0000, 0x00008000, 968 ); //   coef read 968
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x002a, 0x0000, 0x00008000, 972 ); //   coef read 972
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x002b, 0x0000, 0x00008000, 976 ); //   coef read 976
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x002c, 0x0000, 0x00008000, 980 ); //   coef read 980
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x002d, 0x0000, 0x00008000, 984 ); //   coef read 984
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x002e, 0x0000, 0x00008000, 988 ); //   coef read 988
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x002f, 0x0000, 0x00008000, 992 ); //   coef read 992
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0030, 0x0000, 0x00008000, 996 ); //   coef read 996
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0031, 0x0000, 0x00008000, 1000 ); //   coef read 1000
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0032, 0x0000, 0x00008000, 1004 ); //   coef read 1004
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0033, 0x0000, 0x00008000, 1008 ); //   coef read 1008
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0034, 0x0000, 0x00008000, 1012 ); //   coef read 1012
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0035, 0x0000, 0x00008000, 1016 ); //   coef read 1016
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0036, 0x0000, 0x00008000, 1020 ); //   coef read 1020
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0037, 0x0000, 0x00008000, 1024 ); //   coef read 1024
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0038, 0x0000, 0x00008000, 1028 ); //   coef read 1028
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0039, 0x0000, 0x00008000, 1032 ); //   coef read 1032
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x003a, 0x0000, 0x00008000, 1036 ); //   coef read 1036
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x003b, 0x0000, 0x00008000, 1040 ); //   coef read 1040
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x003c, 0x0000, 0x00008000, 1044 ); //   coef read 1044
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x003d, 0x0000, 0x00008000, 1048 ); //   coef read 1048
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x003e, 0x0000, 0x00008000, 1052 ); //   coef read 1052
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x003f, 0x0000, 0x00008000, 1056 ); //   coef read 1056
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0040, 0x0000, 0x00008000, 1060 ); //   coef read 1060
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0041, 0x0000, 0x00008000, 1064 ); //   coef read 1064
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0042, 0x0000, 0x00008000, 1068 ); //   coef read 1068
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0043, 0x0000, 0x00008000, 1072 ); //   coef read 1072
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0044, 0x0000, 0x00008000, 1076 ); //   coef read 1076
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0045, 0x0000, 0x00008000, 1080 ); //   coef read 1080
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0046, 0x0000, 0x00008000, 1084 ); //   coef read 1084
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0047, 0x0000, 0x00008000, 1088 ); //   coef read 1088
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0048, 0x0000, 0x00008000, 1092 ); //   coef read 1092
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0049, 0x0000, 0x00008000, 1096 ); //   coef read 1096
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x004a, 0x0000, 0x00008000, 1100 ); //   coef read 1100
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x004b, 0x0000, 0x00008000, 1104 ); //   coef read 1104
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x004c, 0x0000, 0x00008000, 1108 ); //   coef read 1108
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x004d, 0x0000, 0x00008000, 1112 ); //   coef read 1112
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x004e, 0x0000, 0x00008000, 1116 ); //   coef read 1116
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x004f, 0x0000, 0x00008000, 1120 ); //   coef read 1120
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0050, 0x0000, 0x00008000, 1124 ); //   coef read 1124
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0051, 0x0000, 0x00008000, 1128 ); //   coef read 1128
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0052, 0x0000, 0x00008000, 1132 ); //   coef read 1132
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0053, 0x0000, 0x00008000, 1136 ); //   coef read 1136
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0054, 0x0000, 0x00008000, 1140 ); //   coef read 1140
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0055, 0x0000, 0x00008000, 1144 ); //   coef read 1144
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0056, 0x0000, 0x00008000, 1148 ); //   coef read 1148
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0057, 0x0000, 0x00008000, 1152 ); //   coef read 1152
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0058, 0x0000, 0x00000400, 1156 ); //   coef read 1156
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0059, 0x0000, 0x00000074, 1160 ); //   coef read 1160
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x005a, 0x0000, 0x0000007f, 1164 ); //   coef read 1164
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x005b, 0x0000, 0x00000010, 1168 ); //   coef read 1168
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x005c, 0x0000, 0x00000020, 1172 ); //   coef read 1172
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x005d, 0x0000, 0x00002d7f, 1176 ); //   coef read 1176
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x005e, 0x0000, 0x00002d7f, 1180 ); //   coef read 1180
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x005f, 0x0000, 0x00001600, 1184 ); //   coef read 1184
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0060, 0x0000, 0x00000000, 1188 ); //   coef read 1188
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0061, 0x0000, 0x00000000, 1192 ); //   coef read 1192
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0062, 0x0000, 0x00000000, 1196 ); //   coef read 1196
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0063, 0x0000, 0x00000000, 1200 ); //   coef read 1200
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0064, 0x0000, 0x00000000, 1204 ); //   coef read 1204
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0065, 0x0000, 0x00000000, 1208 ); //   coef read 1208
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0066, 0x0000, 0x00000000, 1212 ); //   coef read 1212
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0067, 0x0000, 0x00000000, 1216 ); //   coef read 1216
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0068, 0x0000, 0x00000000, 1220 ); //   coef read 1220
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0069, 0x0000, 0x00000000, 1224 ); //   coef read 1224
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x006a, 0x0000, 0x00000000, 1228 ); //   coef read 1228
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x006b, 0x0000, 0x00000000, 1232 ); //   coef read 1232
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x006c, 0x0000, 0x00000000, 1236 ); //   coef read 1236
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x006d, 0x0000, 0x00000000, 1240 ); //   coef read 1240
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x006e, 0x0000, 0x00000000, 1244 ); //   coef read 1244
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x006f, 0x0000, 0x00000000, 1248 ); //   coef read 1248
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0070, 0x0000, 0x00000000, 1252 ); //   coef read 1252
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0071, 0x0000, 0x00000000, 1256 ); //   coef read 1256
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0072, 0x0000, 0x00000000, 1260 ); //   coef read 1260
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0073, 0x0000, 0x00000000, 1264 ); //   coef read 1264
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0074, 0x0000, 0x00000000, 1268 ); //   coef read 1268
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0075, 0x0000, 0x00000001, 1272 ); //   coef read 1272
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0076, 0x0000, 0x00000009, 1276 ); //   coef read 1276
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0077, 0x0000, 0x00000000, 1280 ); //   coef read 1280
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0078, 0x0000, 0x00000000, 1284 ); //   coef read 1284
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0079, 0x0000, 0x00000000, 1288 ); //   coef read 1288
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x007a, 0x0000, 0x00000000, 1292 ); //   coef read 1292
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x007b, 0x0000, 0x00000000, 1296 ); //   coef read 1296
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x007c, 0x0000, 0x00000000, 1300 ); //   coef read 1300
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x007d, 0x0000, 0x00000000, 1304 ); //   coef read 1304
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x007e, 0x0000, 0x00000000, 1308 ); //   coef read 1308
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x007f, 0x0000, 0x00000000, 1312 ); //   coef read 1312
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0080, 0x0000, 0x00000000, 1316 ); //   coef read 1316
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0081, 0x0000, 0x00000000, 1320 ); //   coef read 1320
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0082, 0x0000, 0x0000ff00, 1324 ); //   coef read 1324


}

static void read_virtual_widgets(struct hda_codec *codec)
{
       // setup the virtual widgets

        unsigned int retval;

        mycodec_info(codec, "command nid start read_virtual_widgets\n");

        // copied to outer routine

        // moved to outer routine

        retval = snd_hda_codec_read_check(codec, 0x48, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 1335); // 0x048f0005
        retval = snd_hda_codec_read_check(codec, 0x48, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00000000, 1336); // 0x048f0009
        retval = snd_hda_codec_read_check(codec, 0x48, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 1337); // 0x048f000f
        retval = snd_hda_codec_read_check(codec, 0x48, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 1338); // 0x048f000a
        retval = snd_hda_codec_read_check(codec, 0x48, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 1339); // 0x048f000b
        retval = snd_hda_codec_read_check(codec, 0x48, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 1340); // 0x048f0012
        retval = snd_hda_codec_read_check(codec, 0x48, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 1341); // 0x048f000d
        retval = snd_hda_codec_read_check(codec, 0x48, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00000000, 1342); // 0x048f0009
        retval = snd_hda_codec_read_check(codec, 0x49, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 1344); // 0x049f0005
        retval = snd_hda_codec_read_check(codec, 0x49, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00000000, 1345); // 0x049f0009
        retval = snd_hda_codec_read_check(codec, 0x49, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 1346); // 0x049f000f
        retval = snd_hda_codec_read_check(codec, 0x49, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 1347); // 0x049f000a
        retval = snd_hda_codec_read_check(codec, 0x49, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 1348); // 0x049f000b
        retval = snd_hda_codec_read_check(codec, 0x49, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 1349); // 0x049f0012
        retval = snd_hda_codec_read_check(codec, 0x49, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 1350); // 0x049f000d
        retval = snd_hda_codec_read_check(codec, 0x49, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00000000, 1351); // 0x049f0009
        retval = snd_hda_codec_read_check(codec, 0x4a, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 1353); // 0x04af0005
        retval = snd_hda_codec_read_check(codec, 0x4a, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00000000, 1354); // 0x04af0009
        retval = snd_hda_codec_read_check(codec, 0x4a, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 1355); // 0x04af000f
        retval = snd_hda_codec_read_check(codec, 0x4a, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 1356); // 0x04af000a
        retval = snd_hda_codec_read_check(codec, 0x4a, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 1357); // 0x04af000b
        retval = snd_hda_codec_read_check(codec, 0x4a, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 1358); // 0x04af0012
        retval = snd_hda_codec_read_check(codec, 0x4a, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 1359); // 0x04af000d
        retval = snd_hda_codec_read_check(codec, 0x4a, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00000000, 1360); // 0x04af0009
        retval = snd_hda_codec_read_check(codec, 0x4b, 0, AC_VERB_PARAMETERS, 0x00000005, 0x00000000, 1362); // 0x04bf0005
        retval = snd_hda_codec_read_check(codec, 0x4b, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00000000, 1363); // 0x04bf0009
        retval = snd_hda_codec_read_check(codec, 0x4a, 0, AC_VERB_PARAMETERS, 0x0000000f, 0x00000000, 1364); // 0x04bf000f
        retval = snd_hda_codec_read_check(codec, 0x4b, 0, AC_VERB_PARAMETERS, 0x0000000a, 0x00000000, 1365); // 0x04bf000a
        retval = snd_hda_codec_read_check(codec, 0x4b, 0, AC_VERB_PARAMETERS, 0x0000000b, 0x00000000, 1366); // 0x04bf000b
        retval = snd_hda_codec_read_check(codec, 0x4b, 0, AC_VERB_PARAMETERS, 0x00000012, 0x00000000, 1367); // 0x04bf0012
        retval = snd_hda_codec_read_check(codec, 0x4b, 0, AC_VERB_PARAMETERS, 0x0000000d, 0x00000000, 1368); // 0x04bf000d
        retval = snd_hda_codec_read_check(codec, 0x4b, 0, AC_VERB_PARAMETERS, 0x00000009, 0x00000000, 1369); // 0x04bf0009


        mycodec_info(codec, "command nid end   read_virtual_widgets\n");

}


static void enable_i2c(struct hda_codec *codec)
{

        // AppleBusControllerCS8409::init


        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001); // 0x04770301

        // codes from windows cs4208_38.inf file
        // 0x9008 = PLL1_EN(0x1000),I2C_EN(0x8)
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0000, 0x0000, 0x00009008, 1691 ); // AppleHDAFunctionGroupCS8409::enableI2C  coef read 1691
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0000, 0x9008, 0x00000000, 1695 ); // AppleHDAFunctionGroupCS8409::enableI2C  coef write 1695

        // 0x0002 0x0080 +GPIO_I2C (0x80) not used ASP1_BUS_IDLE = 0x200 ASP2_BUS_IDLE = 0x800 (0b1010) ASP1/2_BUS_IDLE = 10
        // 0x005b undocumented
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0002, 0x0000, 0x00000000, 1699 ); // AppleHDAFunctionGroupCS8409::enableI2C  coef read 1699
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0002, 0x0080, 0x00000000, 1703 ); // AppleHDAFunctionGroupCS8409::enableI2C  coef write 1703
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0002, 0x0000, 0x00000080, 1707 ); // AppleHDAFunctionGroupCS8409::enableI2C  coef read 1707
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x005b, 0x0000, 0x00000010, 1711 ); // AppleHDAFunctionGroupCS8409::enableI2C  coef read 1711
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x005b, 0x0010, 0x00000000, 1715 ); // AppleHDAFunctionGroupCS8409::enableI2C  coef write 1715

        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0000, 0x0000, 0x00009008, 1719 ); // AppleHDAFunctionGroupCS8409::enableI2C  coef read 1719
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0000, 0x9000, 0x00000000, 1723 ); // AppleHDAFunctionGroupCS8409::enableI2C  coef write 1723


}


static void init_for_node_vendor(struct hda_codec *codec)
{
        int coef_idx = 0x1a;

        // this is AppleHDAFunctionGroupCS8409::initForNodeID

        mycodec_info(codec, "command init_for_node_vendor start\n");

        // these 2 items seem to enable the i2c clock - but we havent enabled i2c yet!!
        // whats the difference??
        // Im certain this is enabling the i2c clock
        // codes from windows cs4208_38.inf file
        // 0x9008 = PLL1_EN(0x1000),I2C_EN(0x8)
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0000, 0x0000, 0x00009008, 1371 ); //   coef read 1371
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0000, 0x9008, 0x00000000, 1375 ); //   coef write 1375

        // clear these coefs
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0001, 0x0000, 0x00000000, 1379 ); //   coef read 1379
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0001, 0x0000, 0x00000000, 1383 ); //   coef write 1383
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0017, 0x0000, 0x00000000, 1387 ); //   coef write 1387
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0018, 0x0000, 0x00000000, 1391 ); //   coef write 1391
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0002, 0x0000, 0x00000000, 1395 ); //   coef write 1395

        //coef_ret = cs_8409_vendor_coef_set(codec, 0x19, 0x8000);
        cs_8409_vendor_coef_set(codec, 0x19, 0x8000);

        //if (coef_ret == -1) error;

        while (coef_idx <= 0x57)
        {
                //coef_ret = cs_8409_vendor_coef_set(codec, coef_idx, 0x8000);
                cs_8409_vendor_coef_set(codec, coef_idx, 0x8000);

                //if (coef_ret == -1) error;

                coef_idx++;
        }

        // 0x82 0x0000 ASP1/2_xxx_EN = 0, DMIC1/2_SCL_EN = 0
        // others not documented cs4208_38.inf
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x000a, 0x0000, 0x00000000, 1651 ); //   coef write 1651
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0082, 0x0000, 0x00000000, 1655 ); //   coef write 1655
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x006b, 0x001f, 0x00000000, 1659 ); //   coef write 1659
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x006c, 0x001f, 0x00000000, 1663 ); //   coef write 1663
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0082, 0x0000, 0x00000000, 1667 ); //   coef write 1667


        mycodec_info(codec, "command init_for_node_vendor end\n");

}

static void determine_speaker_id(struct hda_codec *codec)
{
        int retval;

        // this is determineSpeakerID
        // this does not make sense - this just checks a GPIO pin??

        mycodec_info(codec, "command determine_speaker_id start\n");

        // this is call AppleHDAFunctionGroup::setGPIOEnable in determineSpeakerID

        if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00)
        {

                //retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DATA, 0x00000000, 0x00000000, 1672); // 0x001f1500


                //retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DATA, 0x00000000, 0x00000000, 1674); // 0x001f1500

                snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, 0x00000008); // 0x00171608

                retval = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DATA, 0x00000000); // 0x001f1500

                mycodec_info(codec, "command determine_speaker_id gpio mask 0x8 data 0x%08x\n", retval);

                snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, 0x0000000c); // 0x0017160c

                retval = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DATA, 0x00000000); // 0x001f1500

                mycodec_info(codec, "command determine_speaker_id gpio mask 0xc data 0x%08x\n", retval);

	}
	else
        {

                //retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DATA, 0x00000000, 0x00000004, 1672); // 0x001f1500

                snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, 0x04); // 0x00171604

                retval = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DATA, 0x00000000); // 0x001f1500

                mycodec_info(codec, "command determine_speaker_id gpio mask 0x4 data 0x%08x\n", retval);

	}

        mycodec_info(codec, "command determine_speaker_id end\n");

}


static void enable_GPIforUR(struct hda_codec *codec, int mask)
{
        int retval;


        // AppleHDAFunctionGroupCS8409::enableGPIforUR

        mycodec_info(codec, "command enable_GPIforUR start\n");


        // this is AppleHDAFunctionGroup::setGPIOEnable in AppleHDAFunctionGroup::enableGPIforUR

        // this is AppleHDAFunctionGroup::setGPIODirection in AppleHDAFunctionGroup::enableGPIforUR


        //retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_WAKE_MASK, 0x00000000, 0x00000000, 1735); // 0x001f1800
        //retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_UNSOLICITED_RSP_MASK, 0x00000000, 0x00000000, 1737); // 0x001f1900


        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, mask); // 0x00171605

        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DIRECTION, 0x00000000); // 0x00171700

        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_WAKE_MASK, 0x00000000, 0x00000000, 1735); // 0x001f1800

        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_WAKE_MASK, 0x00000001); // 0x00171801

        retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_UNSOLICITED_RSP_MASK, 0x00000000, 0x00000000, 1737); // 0x001f1900

        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_UNSOLICITED_RSP_MASK, 0x00000001); // 0x00171901


        // likely last runVerb of AppleHDAFunctionGroupCS8409::enableGPIforUR
        snd_hda_codec_write(codec, codec->core.afg, 0, 0x7f0, 0x000000b7);


        mycodec_info(codec, "command enable_GPIforUR end\n");

}

        // this may be more likely
        // only issue is that AppleHDATDM_Codec::resetDevice seems to have other functions that seem likely to send i2c data
        // note the setExternalControlForDefaultDeviceTypeAndTag function sends the GPIO updates as noted above
        // but AppleHDATDM_CS42L83::resetDevice contains the 0x1301 to 0x130f sequence
        // AppleHDATDM_CS42L83::init
        //         AppleHDATDM_CS42L83::resetDevice
        //                 AppleHDATDM_Codec::resetDevice
        //                        AppleHDAFunctionGroup::externalControlExistsForDefaultDeviceTypeAndTag(0xf(%rsi), 0x35(%rdx))
        //                        AppleHDAFunctionGroup::setExternalControlForDefaultDeviceTypeAndTag(1(%rsi), 0xf(%rdx), 0x35(%rcx))
        //                                AppleHDAFunctionGroupExternalControl::setExternalControlState(unk(%rsi), unk(%rdx))
        //                        AppleHDAFunctionGroup::setExternalControlForDefaultDeviceTypeAndTag(0(%rsi), 0xf(%rdx), 0x35(%rcx))
        //                                AppleHDAFunctionGroupExternalControl::setExternalControlState(unk(%rsi), unk(%rdx))

        //                                AppleHDAFunctionGroupExternalControl::setExternalControlState
        //                                calls AppleHDAFunctionGroupExternalControl::publicSetExternalControlState
        //                                this appears to be virtual - the definition just asserts
        //                                good candidate is AppleHDAFunctionGroupExternalControl_GPIO::publicSetExternalControlState
        //                                AppleHDAFunctionGroupExternalControl_GPIO::publicSetExternalControlState
        //                                is the function which does the external_control_GPIO_clear0 or external_control_GPIO_set1
        //                                functions below

        //         followed by i2c calls for 0x1301 to 0x130f
        // we have a 2nd set of GPIO clear/set calls which cant figure out where they get called
        // followed by i2c calls 0x1001
        // followed by i2c calls 0x1005
        // followed by AppleHDATDM_CS42L83::_initHW()


static void cs42l83_external_control_GPIO_clear_2(struct hda_codec *codec,int mask);
static void cs42l83_external_control_GPIO_set_2(struct hda_codec *codec,int mask);

void cs42l83_external_control_GPIO(struct hda_codec *codec,int mask)
{

        // from AppleHDATDM_Codec::resetDevice

        // I think this is resetting the device by pulling some line low then high
        // GPIO 2 is for the cs42l83

        // note that AppleHDAFunctionGroupExternalControl::setExternalControlState
        // has an IOSleep() as the first call depending on a value - if non-zero time to sleep
        // if 0 IOSleep() call ignored

        mycodec_info(codec, "command cs42l83_external_control_GPIO start\n");

        // this clearing then setting gpio bit 2


        cs42l83_external_control_GPIO_clear_2(codec,mask);


        cs42l83_external_control_GPIO_set_2(codec,mask);


        mycodec_info(codec, "command cs42l83_external_control_GPIO end\n");

}


static void cs42l83_external_control_GPIO_clear_2(struct hda_codec *codec,int mask)
{


        // plausibly AppleHDAFunctionGroupExternalControl_GPIO::publicSetExternalControlState(bool)

        // AppleHDAFunctionGroup::setGPIODirection
        // AppleHDAFunctionGroup::setGPIOData
        // AppleHDAFunctionGroup::setGPIOEnable


        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DIRECTION, 0x00000002); // 0x00171702
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DATA, 0x00000000); // 0x00171500
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, mask); // 0x00171607


}

static void cs42l83_external_control_GPIO_set_2(struct hda_codec *codec,int mask)
{


        // plausibly AppleHDAFunctionGroupExternalControl_GPIO::publicSetExternalControlState(bool)

        // AppleHDAFunctionGroup::setGPIODirection
        // AppleHDAFunctionGroup::setGPIOData
        // AppleHDAFunctionGroup::setGPIOEnable


        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DIRECTION, 0x00000002); // 0x00171702
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DATA, 0x00000002); // 0x00171502
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, mask); // 0x00171607


}


static void cs42l83_reset(struct hda_codec *codec)
{
        //      AppleHDATDM_CS42L83::resetDevice()

        // these are i2c calls
        // so it seems Apple is using SET_COEF_INDEX, SET_PROC_COEF to write to the local i2c bus
        // writing to coef index 0x59 for the i2c address, reading from 0x5c for i2c status
        // and writing to 0x5d for i2c register, data writes (8 bit each in the 16 bit coef data with register in hi byte)
        // and writing/reading to 0x5e for i2c register, data reads - the write is register with lo byte 0x00
        // and read is data for i2c register (i2c register returned) with data in lo byte

        // based on info from bugs 195671 and 110561
        // and that writing to coef index 0x59 seems to be the i2c address hence the i2c address is 0x90
        // this is likely setting up the headphone/mic jack ic CS42L83A


        cs_8409_vendor_i2cRead(codec, 0x90, 0x1301, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x1302, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x1303, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x1304, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x1305, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x130b, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x130d, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x130e, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x1308, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x130f, 1); // snd_hda

        mycodec_info(codec, "command cs42l83_reset end\n");
}

static int cs42l83_device_id(struct hda_codec *codec)
{
        int retval_dev;
        int retval_rev;
        int ret_id;

        // in AppleHDATDM_CS42L83::init


        retval_dev = cs_8409_vendor_i2cRead(codec, 0x90, 0x1001, 1); // snd_hda
        retval_rev = cs_8409_vendor_i2cRead(codec, 0x90, 0x1005, 1); // snd_hda

        ret_id = ((retval_dev & 0xff) << 16) | (retval_rev & 0xff);

        mycodec_info(codec, "command cs42l83_device_id end\n");

        return ret_id;
}

static void cs42l83_inithw(struct hda_codec *codec)
{

        // AppleHDATDM_CS42L83::_initHW() called from AppleHDATDM_CS42L83::init

        // this triggers the 1st UNSOL response

        mycodec_info(codec, "command cs42l83_inithw start\n");


        cs_8409_vendor_i2cRead(codec, 0x90, 0x1103, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1103, 0x0022, 1); // snd_hda

        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1129, 0x0001, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1320, 0x000f, 1); // snd_hda

        cs_8409_vendor_i2cRead(codec, 0x90, 0x131b, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x131b, 0x0003, 1); // snd_hda

        cs_8409_vendor_i2cWrite(codec, 0x90, 0x2302, 0x003f, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1f01, 0x0000, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1121, 0x00a6, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1316, 0x0000, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1317, 0x0000, 1); // snd_hda

        // this triggers an UNSOL response with interrupt cleared state
        // this writes to SRC Interrupt Mask unmasking all interrupts

        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1318, 0x0000, 1); // snd_hda


        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1319, 0x0000, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x131a, 0x0000, 1); // snd_hda

        cs_8409_vendor_i2cRead(codec, 0x90, 0x131c, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x131c, 0x001a, 1); // snd_hda

        cs_8409_vendor_i2cWrite(codec, 0x90, 0x131e, 0x0000, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x131f, 0x0000, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x1301, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x1302, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x1303, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x1304, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x1305, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x130b, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x130d, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x130e, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x1308, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, 0x90, 0x130f, 1); // snd_hda

        // the following is setting the power register

        // register 0x1101 - Power Down Control 1
        //                   0xff powered down 0x00 powered up
        //                   changed from 0xff to 0xfe (Codec power up)

        cs_8409_vendor_i2cRead(codec, 0x90, 0x1101, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1101, 0x00fe, 1); // snd_hda

        // the following is setting the mic detect register

        // register 0x1b75 - Mic Detect Control 1
        //                   changed from 0x1f ((0x80 LATCH_TO_VP unset, HS_DETECT_LEVEL 1f) to 0x9f (0x80 LATCH_TO_VP set, HS_DETECT_LEVEL 0x1f)

        cs_8409_vendor_i2cRead(codec, 0x90, 0x1b75, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1b75, 0x009f, 1); // snd_hda


        mycodec_info(codec, "command cs42l83_inithw end\n");
}

static void setup_gpio_set_20(struct hda_codec *codec);

static void setup_amps_reset_i2c_max(struct hda_codec *codec)
{
        // based on info from bugs 195671 and 110561
        // and that writing to coef index 0x59 seems to be the i2c address hence the i2c address following are
        // the amps 62, 64, 72, 74
        // also the data being sent does correpond to the registers of the MAX98372 from data sheet
        // which is supposedly similar to the actual MAX98706
        // all analysis of the i2cWrite data is based on the MAX98372 data sheet

        setup_gpio_set_20(codec);

        cs_8409_vendor_i2cWrite(codec, 0x64, 0x0051, 0x0001, 0); // snd_hda

        setup_gpio_set_20(codec);

        cs_8409_vendor_i2cWrite(codec, 0x62, 0x0051, 0x0001, 0); // snd_hda

        setup_gpio_set_20(codec);

        cs_8409_vendor_i2cWrite(codec, 0x74, 0x0051, 0x0001, 0); // snd_hda

        setup_gpio_set_20(codec);

        cs_8409_vendor_i2cWrite(codec, 0x72, 0x0051, 0x0001, 0); // snd_hda

}

static void setup_gpio_set_20(struct hda_codec *codec)
{

        // plausibly AppleHDAFunctionGroupExternalControl_GPIO::publicSetExternalControlState(bool)

        // I think this may be associated with the amps
        // - this is a difference between the MBP 13,1 and SSM amps and 14,3 and MAX amps
        // its either applying power to the amps or taking them out of reset
        // (note that unlike GPIO 2 there doesnt seem to be a clear 20)

        mycodec_info(codec, "command setup_gpio_set_20 start\n");


        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DIRECTION, 0x00000022); // 0x00171722
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DATA, 0x00000022); // 0x00171522
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, 0x00000027); // 0x00171627


        mycodec_info(codec, "command setup_gpio_set_20 end\n");
}


static void setup_amps_reset_i2c_ssm3(struct hda_codec *codec)
{


        cs_8409_vendor_i2cWrite(codec, 0x28, 0x0000, 0x0083, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x2a, 0x0000, 0x0083, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x2c, 0x0000, 0x0083, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0x2e, 0x0000, 0x0083, 1); // snd_hda

}


static void setup_gpio_set_10(struct hda_codec *codec);

static void setup_amps_reset_i2c_tas576(struct hda_codec *codec)
{
        // the Texas TAS5764 is undocumented - the nearest seems to be the TAS5760md
        // which has some similarities but some discrepancies
        // for the moment using the TAS5760md registers where they seem to be similar
        // based on info that writing to coef index 0x59 seems to be the i2c address hence the amps i2c address following are

        setup_gpio_set_10(codec);


        cs_8409_vendor_i2cWrite(codec, 0xd8, 0x0001, 0x00fc, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xd8, 0x0002, 0x0004, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xd8, 0x0003, 0x0080, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xd8, 0x0004, 0x00cf, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xd8, 0x0006, 0x0051, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xd8, 0x0008, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xd8, 0x0010, 0x00ff, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xd8, 0x0011, 0x00fc, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xd8, 0x0013, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xd8, 0x0014, 0x0002, 0); // snd_hda

        setup_gpio_set_10(codec);


        cs_8409_vendor_i2cWrite(codec, 0xda, 0x0001, 0x00fc, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xda, 0x0002, 0x0004, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xda, 0x0003, 0x0080, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xda, 0x0004, 0x00cf, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xda, 0x0006, 0x0051, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xda, 0x0008, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xda, 0x0010, 0x00ff, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xda, 0x0011, 0x00fc, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xda, 0x0013, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xda, 0x0014, 0x0002, 0); // snd_hda

        setup_gpio_set_10(codec);


        cs_8409_vendor_i2cWrite(codec, 0xdc, 0x0001, 0x00fc, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xdc, 0x0002, 0x0004, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xdc, 0x0003, 0x0080, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xdc, 0x0004, 0x00cf, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xdc, 0x0006, 0x0051, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xdc, 0x0008, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xdc, 0x0010, 0x00ff, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xdc, 0x0011, 0x00fc, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xdc, 0x0013, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xdc, 0x0014, 0x0002, 0); // snd_hda

        setup_gpio_set_10(codec);


        cs_8409_vendor_i2cWrite(codec, 0xde, 0x0001, 0x00fc, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xde, 0x0002, 0x0004, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xde, 0x0003, 0x0080, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xde, 0x0004, 0x00cf, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xde, 0x0006, 0x0051, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xde, 0x0008, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xde, 0x0010, 0x00ff, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xde, 0x0011, 0x00fc, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xde, 0x0013, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xde, 0x0014, 0x0002, 0); // snd_hda

}

static void setup_gpio_set_10(struct hda_codec *codec)
{

        // plausibly AppleHDAFunctionGroupExternalControl_GPIO::publicSetExternalControlState(bool)

        // I think this may be associated with the amps
        // its either applying power to the amps or taking them out of reset
        // (note that unlike GPIO 2 there doesnt seem to be a clear 10)

	// note that this seems to be following the MAX style setup

        mycodec_info(codec, "command setup_gpio_set_10 start\n");


        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DIRECTION, 0x00000012); // 0x00171712
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_DATA, 0x00000012); // 0x00171512
        snd_hda_codec_write(codec, codec->core.afg, 0, AC_VERB_SET_GPIO_MASK, 0x0000001f); // 0x0017161f


        mycodec_info(codec, "command setup_gpio_set_10 end\n");
}


static void cs42l83_mic_detect(struct hda_codec *codec)
{
        int retval;
        int newval;

        int detect_standby = 0;

        // likely from AppleHDAMikeyInternalCS8409::setupJackDetection
	// which does call enterStandby with 0 arg

        // enterStandby is only function that issues 0x75 but it doesnt look right
        // mic detect is register name

        // AppleHDATDM_CS42L83::enterStandby

        // so this appears to change 0x1b75 from 0x9f to 0x9f

        // register 0x1b75 - Mic Detect Control 1
        //                   changed from 0x9f ((0x80 LATCH_TO_VP set, HS_DETECT_LEVEL 1f) to 0x9f ((0x80 LATCH_TO_VP set, HS_DETECT_LEVEL 1f)


        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001); // 0x04770301

        // curious - these functions not separated by power down/ups
        // ah - the log may not be ordered - they are output as a bunch at the end!!


        retval = cs_8409_vendor_i2cRead(codec, 0x90, 0x1b75, 1); // snd_hda

        if (detect_standby)
                newval = (retval & 0x7f);
        else
                newval = (retval | 0x80);

        cs_8409_vendor_i2cWrite(codec, 0x90, 0x1b75, 0x009f, 1); // snd_hda

        mycodec_info(codec, "command cs42l83_mic_detect end\n");
}

static void cs42l83_tip_sense(struct hda_codec *codec, int invert)
{
        int retval;
        int newval1;
        int newval;

        // likely in AppleHDAMikeyInternalCS8409::setupJackDetection
	// - only 0x73 readMikey/writeMikey calls seen

        // register 0x1b73 - Tip Sense Control 2
        //                   changed from 0x02 (default) to 0xc0 (short detect)


        retval = cs_8409_vendor_i2cRead(codec, 0x90, 0x1b73, 1); // snd_hda

        // invert indicates inverted signal path for physical jack presence detect circuit

        // following code translated from assembler
        newval1 = (retval & 0x1c);
        if (invert)
                newval = (newval1 | 0xe0);
        else
                newval = (newval1 | 0xc0);


        if (invert)
                cs_8409_vendor_i2cWrite(codec, 0x90, 0x1b73, 0x00e0, 1); // snd_hda
        else
                cs_8409_vendor_i2cWrite(codec, 0x90, 0x1b73, 0x00c0, 1); // snd_hda

        mycodec_info(codec, "command cs42l83_tip_sense end\n");
}





static int tdm_in_use(struct hda_codec *codec, int where_flag)
{
        int coef_ret = 0;
        int coef_idx = 0;

        // re-implementation of AppleHDATDMBusManagerCS8409::tdmInUse
        mycodec_info(codec, "command tdmInUse start %d\n", where_flag);

        // note on OSX the coef get functions returns a status value with read value stored in passed address
        // on linux it seems -1 is an error return

        coef_ret = cs_8409_vendor_coef_get(codec, 0x19);

        //if (coef_ret == -1) error;

        coef_idx = 0x1a;

        do {

                if ((short)coef_ret >= 0) {
                        mycodec_info(codec, "command tdmInUse 1 end %d\n", where_flag);
                        return 1;
                }

                coef_ret = cs_8409_vendor_coef_get(codec, coef_idx);

                //if (coef_ret == -1) error;

                coef_idx++;

        } while (coef_idx <= 0x57);

        mycodec_info(codec, "command tdmInUse 0 end %d\n", where_flag);

        return 0;

}


static int cs42l83_headphone_sense(struct hda_codec *codec)
{
        int retval = 0;

        // AppleHDATDM_Codec::getHeadphonePinSense(bool*, unsigned int*)

        // register 0x1b77 - Detect Status 1
        //                   value 0x96 0x80 HP plugged bias 0x16


        retval = cs_8409_vendor_i2cRead(codec, 0x90, 0x1b77, 1); // snd_hda

        mycodec_info(codec, "cs42l83_headphone_sense - 0x%04x\n", retval);

        return retval;
}

static int read_gpio_status_check(struct hda_codec *codec)
{
        int retval;

        // should these be done powered down??
        // lets check power state here

        retval = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_GPIO_DATA, 0x00000000); // 0x001f1500

        mycodec_info(codec, "command read_gpio_status_check %x\n", retval);

        return retval;
}


static void cs_8409_intmike_format_setup_enable(struct hda_codec *codec, int hda_format, int powered_down)
{
        int ret_coef9 = 0;
        int new_coef9 = 0;

        struct cs8409_apple_spec *spec = codec->spec;

        // 0x44 -> 0x22 is internal (I think) mike input (macbook pro)

        // now updated to not write the Apple format but use my format setting routines
        // (remember we have limited the allowed formats to acceptable ones)
        // note that apparently we can set the format with the nid powered down but for setting the
        // stream id the nid has to be powered up
        // this seems to be used a lot in plugin/unplug headset in a powered down state
        // - but when capturing no power changes done

        // for some very strange reason we setup a 4 channel format after unplug of headset with mike
        // - otherwise its 2 channel - pass the format to allow for this


        // now assuming have saved the stream info prior to calling this function


        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 10515); // 0x022f0500
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000030, 10518); // 0x022f0500
        //if (powered_down) hda_set_node_power_state(codec, 0x22, AC_PWRST_D0);
        if (powered_down) hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D0);


        // using the stored stream parameters update nid 0x22 stream parameters
        // we have limited the allowed formats so should only have working formats here
        cs_8409_really_update_stream_format(codec, spec->intmike_adc_nid, 1, 1, 0);


        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 10521); // 0x022f0500
        //if (powered_down) hda_set_node_power_state(codec, 0x22, AC_PWRST_D3);
        if (powered_down) hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D3);

        ret_coef9 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0009, 0x0000, 0x000000b3, 0 ); // AppleHDAWidgetCS8409::setConnectionSelect  coef read 10523
        //new_coef9 = (ret_coef9 | 0x20); // note most of the time it just seems to copy the value because bit 0x20 already set on input
        //                                // only on boot does this get set
        new_coef9 = (ret_coef9 | spec->reg9_intmike_dmic_mo); // note most of the time it just seems to copy the value because bit 0x20 already set on input
                                                              // only on boot does this get set
        myprintk_dbg("snd_hda_intel: masked cs_8409_intmike_format_setup_enable coef 0x09 update 0x%04x 0x%04x \n", ret_coef9, new_coef9);
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0009, new_coef9, 0x00000000, 0 ); // AppleHDAWidgetCS8409::setConnectionSelect  coef write 10527

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_CONNECT_SEL, 0x00000000); // 0x02270100

}


static void cs_8409_volume_set(struct hda_codec *codec, hda_nid_t nid, int volume)
{
        int retgain;
        int newgain;

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000); // 0x022b2000

        newgain = (retgain & 0x80) | (volume & 0x7f) | 0x6000;

        snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x02236027

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000); // 0x022b0000

        newgain = (retgain & 0x80) | (volume & 0x7f) | 0x5000;

        snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x02235027

}

static void cs_8409_volume_mute(struct hda_codec *codec, hda_nid_t nid)
{
        int retgain;
        int newgain;

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000); // 0x022b2000

        newgain = (retgain & 0x7f) | 0x80 | 0x6000;

        snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x02236000

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000); // 0x022b0000

        newgain = (retgain & 0x7f) | 0x80 | 0x5000;

        snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x02235027

}

static void cs_8409_volume_unmute(struct hda_codec *codec, hda_nid_t nid)
{
        int retgain;
        int newgain;

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000); // 0x022b2000

        newgain = (retgain & 0x7f) | 0x6000;

        snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x02236000

        retgain = snd_hda_codec_read(codec, nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000); // 0x022b0000

        newgain = (retgain & 0x7f) | 0x5000;

        snd_hda_codec_write(codec, nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x02235027

}

static void cs_8409_intmike_volume_set(struct hda_codec *codec, int volume)
{
        struct cs8409_apple_spec *spec = codec->spec;
        cs_8409_volume_set(codec, spec->intmike_adc_nid, volume);
}

static void cs_8409_linein_volume_set(struct hda_codec *codec, int volume)
{
        struct cs8409_apple_spec *spec = codec->spec;
        cs_8409_volume_set(codec, spec->linein_amp_nid, volume);
}

static void cs_8409_intmike_volume_unmute(struct hda_codec *codec)
{
        struct cs8409_apple_spec *spec = codec->spec;
        cs_8409_volume_unmute(codec, spec->intmike_adc_nid);
}

static void cs_8409_linein_volume_unmute(struct hda_codec *codec)
{
        struct cs8409_apple_spec *spec = codec->spec;
        cs_8409_volume_unmute(codec, spec->linein_amp_nid);
}

static void cs_8409_intmike_volume_mute(struct hda_codec *codec)
{
        struct cs8409_apple_spec *spec = codec->spec;
        cs_8409_volume_mute(codec, spec->intmike_adc_nid);
}

static void cs_8409_linein_volume_mute(struct hda_codec *codec)
{
        struct cs8409_apple_spec *spec = codec->spec;
        cs_8409_volume_mute(codec, spec->linein_amp_nid);
}


static void cs_8409_intmike_volume_setup(struct hda_codec *codec, int volume)
{
        int retgain;
        int newgain;

        struct cs8409_apple_spec *spec = codec->spec;

        // plausibly AppleHDAWidget::setWidgetAmplifierGain

        //retgain = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x00000033, 0); // 0x022b2000
        retgain = snd_hda_codec_read_check(codec, spec->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x00000033, 0); // 0x022b2000

        newgain = (retgain & 0x80) | (volume & 0x7f) | 0x6000;

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x02236027


        //retgain = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x00000033, 0); // 0x022b0000
        retgain = snd_hda_codec_read_check(codec, spec->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x00000033, 0); // 0x022b0000

        newgain = (retgain & 0x80) | (volume & 0x7f) | 0x5000;

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x02235027


        // mute
        // plausibly AppleHDAWidget::setWidgetAmplifierMute

        //retgain = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x00000027, 0); // 0x022b2000
        retgain = snd_hda_codec_read_check(codec, spec->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x00000027, 0); // 0x022b2000

        newgain = (retgain & 0x7f) | 0x80 | 0x6000;

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x022360a7


        //retgain = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x00000027, 0); // 0x022b0000
        retgain = snd_hda_codec_read_check(codec, spec->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x00000027, 0); // 0x022b0000

        newgain = (retgain & 0x7f) | 0x80 | 0x5000;

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x022350a7


        // this is working on node 0x44 macbook pro
        // plausibly AppleHDAWidget::setWidgetAmplifierGain

        //retgain = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x00000000, 0); // 0x044b2000
        retgain = snd_hda_codec_read_check(codec, spec->intmike_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x00000000, 0); // 0x044b2000

        newgain = (retgain & 0x80) | (volume & 0x7f) | 0x6000;

        snd_hda_codec_write(codec, spec->intmike_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x04436000


        //retgain = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x00000000, 0); // 0x044b0000
        retgain = snd_hda_codec_read_check(codec, spec->intmike_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x00000000, 0); // 0x044b0000

        newgain = (retgain & 0x80) | (volume & 0x7f) | 0x5000;

        snd_hda_codec_write(codec, spec->intmike_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x04435000


}

static void cs_8409_linein_volume_setup(struct hda_codec *codec, int volume)
{
        int retgain;
        int newgain;

        struct cs8409_apple_spec *spec = codec->spec;

        // so as far as I can see the 1st section sets the gain and the second section sets the mute
        // it appears we do masked updates

        //volume = 0x27;

        // plausibly AppleHDAWidget::setWidgetAmplifierGain

        //retgain = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000b3, 0); // 0x023b2000
        retgain = snd_hda_codec_read_check(codec, spec->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000b3, 0); // 0x023b2000

        newgain = (retgain & 0x80) | (volume & 0x7f) | 0x6000;

        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x000060a7); // 0x023360a7


        //retgain = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000b3, 0); // 0x023b0000
        retgain = snd_hda_codec_read_check(codec, spec->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000b3, 0); // 0x023b0000

        newgain = (retgain & 0x80) | (volume & 0x7f) | 0x5000;

        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x023350a7


        // mute
        // plausibly AppleHDAWidget::setWidgetAmplifierMute

        //retgain = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000a7, 0); // 0x023b2000
        retgain = snd_hda_codec_read_check(codec, spec->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000a7, 0); // 0x023b2000

        newgain = (retgain & 0x7f) | 0x80 | 0x6000;

        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x023360a7


        //retgain = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000a7, 0); // 0x023b0000
        retgain = snd_hda_codec_read_check(codec, spec->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000a7, 0); // 0x023b0000

        newgain = (retgain & 0x7f) | 0x80 | 0x5000;

        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, newgain); // 0x023350a7


        // this is working on node 0x45 macbook pro

        // plausibly AppleHDAWidget::setWidgetAmplifierGain

        //retgain = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x00000000, 0); // 0x045b2000
        retgain = snd_hda_codec_read_check(codec, spec->linein_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x00000000, 0); // 0x045b2000

        snd_hda_codec_write(codec, spec->linein_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00006000); // 0x04536000


        //retgain = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x00000000, 0); // 0x045b0000
        retgain = snd_hda_codec_read_check(codec, spec->linein_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x00000000, 0); // 0x045b0000

        snd_hda_codec_write(codec, spec->linein_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00005000); // 0x04535000


}


static void cs_8409_intmike_stream_on_nid(struct hda_codec *codec)
{
        int retval;
        int reg_coef82 = 0;
        int new_coef82 = 0;

        struct cs8409_apple_spec *spec = codec->spec;

        reg_coef82 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0082, 0x0000, 0x00005400, 0 ); //   coef read 10544

        new_coef82 = (reg_coef82 | spec->reg82_intmike_dmic_scl);
        myprintk_dbg("snd_hda_intel: masked cs_8409_intmike_stream_on_nid coef 0x0082 update 0x%04x 0x%04x \n", reg_coef82, new_coef82);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0082, new_coef82, 0x00000000, 0 ); //   coef write 10548

        //retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 0); // 0x044f0700
        retval = snd_hda_codec_read_check(codec, spec->intmike_nid, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 0); // 0x044f0700

        snd_hda_codec_write(codec, spec->intmike_nid, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000020); // 0x04470720


}


static void cs_8409_intmike_format_setup_disable(struct hda_codec *codec)
{
        int retval;
        int reg_coef82 = 0;
        int new_coef82 = 0;

        struct cs8409_apple_spec *spec = codec->spec;


        // set to defaults and disable input
        // note here we really reset to 0 format in addition to stream id 0/channel id 0

        // note this means the cached stream data in the hda_cvt_setup struct will now be inconsistent
        // we need to ensure any further stream format re-update MUST be a forced update
        // still not clear if should be calling eg __snd_hda_codec_cleanup_stream


        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12217); // 0x022f0500
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000030, 12220); // 0x022f0500
        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x02270600


        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12223); // 0x022f0500
        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D3);

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000); // 0x02220000


        // AppleHDAWidgetCS8409::configurePinForIO(bool)??
        reg_coef82 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0082, 0x0000, 0x0000a801, 0 ); //   coef read 12226

        new_coef82 = (reg_coef82 & ~spec->reg82_intmike_dmic_scl);
        myprintk_dbg("snd_hda_intel: masked cs_8409_intmike_format_setup_disable coef 0x0082 update 0x%04x 0x%04x \n", reg_coef82, new_coef82);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0082, new_coef82, 0x00000000, 0 ); //   coef write 12230

        //retval = snd_hda_codec_read_check(codec, 0x44, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000020, 0); // 0x044f0700
        retval = snd_hda_codec_read_check(codec, spec->intmike_nid, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000020, 0); // 0x044f0700

        snd_hda_codec_write(codec, spec->intmike_nid, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x04470700


}


static void cs_8409_linein_format_setup_disable(struct hda_codec *codec)
{
        int retval;
        int reg_coef82 = 0;
        int new_coef82 = 0;

        struct cs8409_apple_spec *spec = codec->spec;

        // 0x45 -> 0x23 is line input (macbook pro)


        // set to defaults and disable input
        // note here we really reset to 0 format in addition to stream id 0/channel id 0

        // note this means the cached stream data in the hda_cvt_setup struct will now be inconsistent
        // we need to ensure any further stream format re-update MUST be a forced update
        // still not clear if should be calling eg __snd_hda_codec_cleanup_stream


        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12248); // 0x023f0500
        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000030, 12251); // 0x023f0500
        hda_set_node_power_state(codec, spec->linein_amp_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x02370600


        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12254); // 0x023f0500
        hda_set_node_power_state(codec, spec->linein_amp_nid, AC_PWRST_D3);

        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000); // 0x02320000


        reg_coef82 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0082, 0x0000, 0x0000a800, 0 ); //   coef read 12257

        new_coef82 = (reg_coef82 & ~spec->reg82_linein_dmic_scl);
        myprintk_dbg("snd_hda_intel: masked cs_8409_linein_format_setup_disable coef 0x0082 update 0x%04x 0x%04x \n", reg_coef82, new_coef82);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0082, new_coef82, 0x00000000, 0 ); //   coef write 12261

        //retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 0); // 0x045f0700
        retval = snd_hda_codec_read_check(codec, spec->linein_nid, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 0); // 0x045f0700

        snd_hda_codec_write(codec, spec->linein_nid, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x04570700


}


static void cs_8409_intmike_stream_conn_off(struct hda_codec *codec)
{
        int retval;

        struct cs8409_apple_spec *spec = codec->spec;

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001); // 0x04770301

        // 0x44 -> 0x22 is internal (I think) mike input (macbook pro)

        retval = snd_hda_codec_read_check(codec, spec->intmike_adc_nid, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000000, 0); // 0x022f0600

        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000000, 0); // 0x022f0600

        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12160); // 0x022f0500
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000030, 12163); // 0x022f0500
        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x02270600


        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12166); // 0x022f0500
        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D3);

        // this seems to be updating the coef index associated with setConnectionSelect
        // unable to figure where this is coming from currently
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0009, 0x0000, 0x0000, 0x00000033, 0x0033, 0 ); // coef write mask 12168

}

static void cs_8409_linein_stream_conn_off(struct hda_codec *codec)
{
        int retval;

        struct cs8409_apple_spec *spec = codec->spec;

        // Im thinking of a bugfix here to turn off bit 0x80 of index 0x0009

        // 0x45 -> 0x23 is line input (macbook pro)

        retval = snd_hda_codec_read_check(codec, spec->linein_amp_nid, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000000, 0); // 0x023f0600

        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000000, 0); // 0x023f0600

        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12175); // 0x023f0500
        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000030, 12178); // 0x023f0500
        hda_set_node_power_state(codec, spec->linein_amp_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x02370600


        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12181); // 0x023f0500
        hda_set_node_power_state(codec, spec->linein_amp_nid, AC_PWRST_D3);

        // this seems to be updating the coef index associated with setConnectionSelect
        // unable to figure where this is coming from currently
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0009, 0x0000, 0x0000, 0x00000033, 0x0033, 0 ); // coef write mask 12183
        // possible correct mask to use

}

static void cs_8409_intmike_stream_off_nid(struct hda_codec *codec)
{

        struct cs8409_apple_spec *spec = codec->spec;

        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12189); // 0x022f0500
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000030, 12192); // 0x022f0500
        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x02270600


        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12195); // 0x022f0500
        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D3);

}

static void cs_8409_linein_stream_off_nid(struct hda_codec *codec)
{

        struct cs8409_apple_spec *spec = codec->spec;

        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12197); // 0x023f0500
        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000030, 12200); // 0x023f0500
        hda_set_node_power_state(codec, spec->linein_amp_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x02370600


        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 12203); // 0x023f0500
        hda_set_node_power_state(codec, spec->linein_amp_nid, AC_PWRST_D3);

}


static void cs_8409_intmike_volume_mute_nouse(struct hda_codec *codec)
{
        int retval;

        struct cs8409_apple_spec *spec = codec->spec;

        // nodes 0x44 is connected to 0x22 which is labelled mic input (macbook pro)


        retval = snd_hda_codec_read_check(codec, spec->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000a7, 0); // 0x022b2000
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000a7, 0); // 0x022b2000
        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x000060b3); // 0x022360b3
        retval = snd_hda_codec_read_check(codec, spec->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000a7, 0); // 0x022b0000
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000a7, 0); // 0x022b0000
        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x000050b3); // 0x022350b3

}

static void cs_8409_linein_volume_mute_nouse(struct hda_codec *codec)
{
        int retval;

        struct cs8409_apple_spec *spec = codec->spec;

        // nodes 0x45 which are connected to 0x23 is labelled as line input (macbook pro)

        retval = snd_hda_codec_read_check(codec, spec->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000a7, 0); // 0x023b2000
        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000a7, 0); // 0x023b2000
        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x000060b3); // 0x023360b3
        retval = snd_hda_codec_read_check(codec, spec->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000a7, 0); // 0x023b0000
        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000a7, 0); // 0x023b0000
        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x000050b3); // 0x023350b3

}

static void cs_8409_intmike_volume_unmute_nouse(struct hda_codec *codec)
{
        int retval;

        struct cs8409_apple_spec *spec = codec->spec;

        // nodes 0x44 is connected to 0x22 which is labelled mic input (macbook pro)

        retval = snd_hda_codec_read_check(codec, spec->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000b3, 0); // 0x022b2000
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000b3, 0); // 0x022b2000
        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00006033); // 0x02236033
        retval = snd_hda_codec_read_check(codec, spec->intmike_adc_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000b3, 0); // 0x022b0000
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000b3, 0); // 0x022b0000
        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00005033); // 0x02235033

}

static void cs_8409_linein_volume_unmute_nouse(struct hda_codec *codec)
{
        int retval;

        struct cs8409_apple_spec *spec = codec->spec;

        // nodes 0x45 which are connected to 0x23 is labelled as line input (macbook pro)

        retval = snd_hda_codec_read_check(codec, spec->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000b3, 0); // 0x023b2000
        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00002000, 0x000000b3, 0); // 0x023b2000
        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00006033); // 0x02336033
        retval = snd_hda_codec_read_check(codec, spec->linein_amp_nid, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000b3, 0); // 0x023b0000
        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_AMP_GAIN_MUTE, 0x00000000, 0x000000b3, 0); // 0x023b0000
        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_AMP_GAIN_MUTE, 0x00005033); // 0x02335033

}


static void cs_8409_setup_TDM_sample_rate(struct hda_codec *codec)
{

        // codes from windows cs4208_38.inf file
        // 0x0001 undocumented (0x0066 = ASP1/2_EN = 1, ASP1/2_STP = 1 ie ASP1_EN = 0x40, ASP2_EN = 0x20, ASP1_STP = 0x4, ASP2_STP = 0x2)
        // 0x0005 0x0001 SCDIV 1:4 (0x005a = ASP1: MCEN = 0, FSD = 010 (0x40), SCPOL_IN/OUT = 1 (0x10), SCDIV = 1:4 ie 0x0-0xf)
        // 0x0004 0x08ff SC_SRCSEL? = PLL1, LCPR = 0xff (0x28FF = (ASP1: MC/SC_SRCSEL = PLL1, LCPR = FFh), 0x2801 = (ASP1: MC/SC_SRCSEL = PLL1, LCPR = 01h))


        // we need to use proper masked versions here - in particular for register 1 which seems to be some form of enable control
        // for the subsystems and bits 0x7f need to pass thro here
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0001, 0x0200, 0x0380, 0x00000200, 0, 0 ); // coef write mask 25

        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0005, 0x0001, 0x0007, 0x00000001, 0, 0 ); // coef write mask 31
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0004, 0x08ff, 0x01ff, 0x000008ff, 0, 0 ); // coef write mask 37
}

static void cs_8409_setup_TDM_proper_amps12(struct hda_codec *codec)
{
        int ret_coef0 = 0;
        int ret_coef1 = 0;
        int new_coef1 = 0;
        int ret_coef71 = 0;
        int new_coef71 = 0;

        // codes from windows cs4208_38.inf file
        // 0x0019 0x0800 = (ASP1.A: TX.LAP = 0, TX.LSZ = 24 bits, TX.LCS = 0)
        // 0x001a 0x0820 = (ASP1.A: TX.RAP = 0, TX.RSZ = 24 bits, TX.RCS = 32)

        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0019, 0x0000, 0x00008800, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef read 44
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0019, 0x0800, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef write 48
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001a, 0x0000, 0x00008820, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef read 52
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x001a, 0x0820, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef write 56

        // codes from windows cs4208_38.inf file
        // 0x0000 0xb000 = PLL2_EN (0x2000) PLL1_EN (0x1000) I2C disabled
        // 0x0004 0x08ff SC_SRCSEL? = PLL1, LCPR = 0xff (0x28FF = (ASP1: MC/SC_SRCSEL = PLL1, LCPR = FFh), 0x2801 = (ASP1: MC/SC_SRCSEL = PLL1, LCPR = 01h))
        // 0x0000 0x9000 = PLL1_EN (0x1000) I2C disabled

        ret_coef0 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0000, 0x0000, 0x00009000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef read 60
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0000, 0xb000, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef write 64
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0004, 0x0000, 0x000008ff, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef read 68
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0004, 0x08ff, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef write 72
        // it seems we re-write what we read just above here - if never plugin headphones its 0x9000
        // after headphone plugin its 0xb0000 - even after unplugging headphones!!
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0000, ret_coef0, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef write 76

        // codes from windows cs4208_38.inf file
        // 0x0003 0x8000 = (ASP1: LCHI = 00h)
        // 0x0005 0x0001 = SCDIV = 1:4 (0x005A = (ASP1: MCEN = 0, FSD = 010 (0x40), SCPOL_IN/OUT = 1 (0x10), SCDIV = 1:4))

        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0003, 0x8000, 0xffff, 0x00008000, 0, 0 ); // coef write mask 80
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0005, 0x0001, 0xffff, 0x00000001, 0, 0 ); // coef write mask 86

        // codes from windows cs4208_38.inf file
        // 0x0082 0x5401 = ASP1_xxx_EN (0x4000) ASP1_xxx_EN (0x1000) ASP1_xxx_EN (0x400) DMIC1_SCL_EN = 1 (0xFC01 = (ASP1/2_xxx_EN = 1, ASP1/2_MCLK_EN = 0, DMIC1_SCL_EN = 1))

        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0082, 0x5400, 0x0000, 0x00000001, 0x5401, 0 ); // coef write mask 92

        // codes from windows cs4208_38.inf file
        // 0x0002 0x0280 = ASP2_BUS_IDLE (0x02) GPIO_I2C (0x0A80 = (ASP1/2_BUS_IDLE = 10, +GPIO_I2C))

        // no evidence this is anything other than 0x0280 yet
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0002, 0x0280, 0xffff, 0x00000280, 0, 0 ); // coef write mask 98

        ret_coef1 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0001, 0x0000, 0x00000200, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef read 104

        new_coef1 = (ret_coef1 & 0xffff) | 0x20;
        myprintk_dbg("snd_hda_intel: masked cs_8409_setup_TDM_proper_amps12 coef 0x01 update 0x%04x 0x%04x \n", ret_coef1, new_coef1);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0001, new_coef1, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef write 108


        tdm_in_use(codec, 1);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x006b, 0x001f, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 117

        ret_coef71 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0071, 0x0000, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef read 121

        new_coef71 = (ret_coef71 & 0xffff) | 0x400f;
        myprintk_dbg("snd_hda_intel: masked cs_8409_setup_TDM_proper_amps12 coef 0x71 update 0x%04x 0x%04x \n", ret_coef71, new_coef71);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0071, new_coef71, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 125

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  write verb 128
}

static void cs_8409_setup_TDM_amps12(struct hda_codec *codec, int setrate, int nullformat)
{
        int retval;
        int ret_coef1 = 0;
        int new_coef1 = 0;

        // this seems to be setup for node 0x02 chain - which seems to use node 0x24 and amps 0x64 and 0x62 (or 0x28 0x2a)


        if (nullformat)
        {
                // note that 0x4033 is Apples fixed format - but this is for boot stage when we have
                // not defined any format yet so just use it - we overwrite below when actually play
                snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_STREAM_FORMAT, 0x00004033); // 0x00224033
                snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x00270600
        }
        else
        {
                // using the stored stream parameters update nid 0x2 stream parameters
                // we have limited the allowed formats so should only have working formats here
                cs_8409_really_update_stream_format(codec, 0x02, 1, 2, 0);
        }


        ret_coef1 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0001, 0x0000, 0x00000200, 0 ); //   coef read 16

        new_coef1 = (ret_coef1 & 0xffff); // not clear what this is setting - no difference between read and write
                                          // however if used in different places the actual value may be different
        myprintk_dbg("snd_hda_intel: masked cs_8409_setup_TDM_amps12 coef 0x01 update 0x%04x 0x%04x \n", ret_coef1, new_coef1);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0001, new_coef1, 0x00000000, 0 ); //   coef write 20

        if (setrate)
                cs_8409_setup_TDM_sample_rate(codec);


        cs_8409_setup_TDM_proper_amps12(codec);


        // enable output node 0x24

        //retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 132); // 0x024f0700
        retval = snd_hda_codec_read(codec, 0x24, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000); // 0x024f0700
        snd_hda_codec_write(codec, 0x24, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000040); // 0x02470740

}


static void play_setup_TDM_amps12(struct hda_codec *codec, int setrate)
{
        cs_8409_setup_TDM_amps12(codec, setrate, 0);
}


static void cs_8409_setup_amp_max(struct hda_codec *codec, int amp_address, int amp_volume, int channel);

static void cs_8409_setup_amp_ssm3(struct hda_codec *codec, int amp_address, int amp_volume, int channel);

static void cs_8409_setup_amp_tas576(struct hda_codec *codec, int amp_address, int amp_volume, int channel, int amp_enable);


static void cs_8409_setup_amps12(struct hda_codec *codec, int amps_enable)
{
        if (codec->core.subsystem_id == 0x106b3900) {
                // use reduced volume - from 0x01 to 0x30 - now passing as argument
                // change channel mapping - make a standard left/right pair
                // so 1st 2 channels are tweeters, 2nd 2 channels are woofers
                cs_8409_setup_amp_max(codec, 0x64, 0x01, 0x00);
                cs_8409_setup_amp_max(codec, 0x62, 0x01, 0x02);
                // use reduced volume - from 0x01 to 0x30 - now passing as argument
                // original mapping:
        }
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {
                // use reduced volume - from 0x01 to 0x30 - now passing as argument
                // change channel mapping - make a standard left/right pair
                // so 1st 2 channels are tweeters, 2nd 2 channels are woofers
                cs_8409_setup_amp_ssm3(codec, 0x28, 0x48, 0x00);
                cs_8409_setup_amp_ssm3(codec, 0x2a, 0x48, 0x02);
                // use reduced volume - from 0x48 to 0x80 - same reduction as for MAXs -24dB
                // original mapping:
        }
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {
                struct cs8409_apple_spec *spec = codec->spec;
                unsigned int vol = spec->spk_mute[0] ? 0x00 : spec->spk_vol[0];
                // NOTE that the TAS57642 amps setup during boot seems to skip the actual speaker power on
                //      hence the addition of the amps_enable parameter
                // use reduced volume - from 0xcf to 0x9f - same reduction as for MAXs -24dB (0.5dB steps)
                // change channel mapping - make a standard left/right pair
                // so 1st 2 channels are tweeters, 2nd 2 channels are woofers
                cs_8409_setup_amp_tas576(codec, 0xd8, vol, 0x00, amps_enable);
                cs_8409_setup_amp_tas576(codec, 0xda, vol, 0x02, amps_enable);
                // use reduced volume - from 0xcf to 0x9f - same reduction as for MAXs -24dB (0.5dB steps)
                // original mapping:
        }
        else {
                dev_warn(hda_codec_dev(codec), "UNKNOWN subsystem id 0x%08x",codec->core.subsystem_id);
        }
}

static void play_setup_amps12(struct hda_codec *codec)
{
        cs_8409_setup_amps12(codec, 1);
}


static void cs_8409_setup_TDM_proper_amps34(struct hda_codec *codec)
{
        int ret_coef71 = 0;
        int new_coef71 = 0;

        // codes from windows cs4208_38.inf file
        // 0x001b 0x0840 = (ASP1.B: TX.LAP = 0, TX.LSZ = 24 bits, TX.LCS = 64)
        // 0x001c 0x0860 = (ASP1.B: TX.RAP = 0, TX.RSZ = 24 bits, TX.RCS = 96)

        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001b, 0x0000, 0x00008840, 0 ); //   coef read 1407
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x001b, 0x0840, 0x00000000, 0 ); //   coef write 1411
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001c, 0x0000, 0x00008860, 0 ); //   coef read 1415
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x001c, 0x0860, 0x00000000, 0 ); //   coef write 1419

        // the following actually reads from 0x19 to 0x57 in a loop if the snd_hda_coef_item returns 0 till the read value
        // does not have the word sign bit set (ie 0x8000) or finish all 0x57


        tdm_in_use(codec, 2);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x006b, 0x001f, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 1428

        ret_coef71 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0071, 0x0000, 0x0000400f, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef read 1432

        new_coef71 = (ret_coef71 & 0xffff) | 0x400f;
        myprintk_dbg("snd_hda_intel: masked cs_8409_setup_TDM_proper_amps34 coef 0x71 update 0x%04x 0x%04x \n", ret_coef71, new_coef71);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0071, new_coef71, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 1436

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  write verb 1439

}

static void cs_8409_setup_TDM_amps34(struct hda_codec *codec, int nullformat)
{
        int retval;
        struct cs8409_apple_spec *spec = codec->spec;

        // this seems to be setup for node 0x03 chain - which seems to use node 0x25 and amps 0x74 and 0x72 (or 0x2c and 0x2e)


        if (nullformat)
        {
                // note that 0x4033 is Apples fixed format - but this is for boot stage when we have
                // not defined any format yet so just use it - we overwrite below when actually play
                // note this updates the channel but not stream id????
                snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_STREAM_FORMAT, 0x00004033); // 0x00224033
                snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000002); // 0x00270602
        }
        else
        {
                // using the stored stream parameters update nid 0x3 stream parameters
                // we have limited the allowed formats so should only have working formats here
                // now realised if we want to pass 2 channel streams to driver then we need to apply same
                // fixup as in snd_hda_multi_out_analog_prepare ie set the channel id of the second nid
                // to same as first nid for 2 channel inputs - rather than 2 if have a 4 channel stream
                mydev_info(hda_codec_dev(codec), "cs_8409_setup_TDM_amps34: stream channels %d\n", spec->stream_channels);
                if (spec->stream_channels == 2)
                        cs_8409_really_update_stream_format(codec, 0x03, 1, 2, 0);
                else
                        cs_8409_really_update_stream_format(codec, 0x03, 1, 2, 2);
        }

        cs_8409_setup_TDM_proper_amps34(codec);


        // enable output on node 0x25

        //retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 1443); // 0x025f0700
        retval = snd_hda_codec_read(codec, 0x25, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000); // 0x025f0700
        snd_hda_codec_write(codec, 0x25, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000040); // 0x02570740

}


static void play_setup_TDM_amps34(struct hda_codec *codec)
{
        cs_8409_setup_TDM_amps34(codec, 0);
}

static void cs_8409_setup_amps34(struct hda_codec *codec, int amps_enable)
{
        if (codec->core.subsystem_id == 0x106b3900) {
                // use reduced volume - from 0x01 to 0x30 - now passing as argument
                // change channel mapping - make a standard left/right pair
                // so 1st 2 channels are tweeters, 2nd 2 channels are woofers
                cs_8409_setup_amp_max(codec, 0x74, 0x01, 0x01);
                cs_8409_setup_amp_max(codec, 0x72, 0x01, 0x03);
                // use reduced volume - from 0x01 to 0x30 - now passing as argument
                // original mapping:
        }
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {
                // use reduced volume - from 0x48 to 0x80 - same reduction as for MAXs -24dB
                // change channel mapping - make a standard left/right pair
                // so 1st 2 channels are tweeters, 2nd 2 channels are woofers
                cs_8409_setup_amp_ssm3(codec, 0x2c, 0x48, 0x01);
                cs_8409_setup_amp_ssm3(codec, 0x2e, 0x48, 0x03);
                // use reduced volume - from 0x48 to 0x80 - same reduction as for MAXs -24dB
                // original mapping:
        }
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {
                struct cs8409_apple_spec *spec = codec->spec;
                unsigned int vol = spec->spk_mute[1] ? 0x00 : spec->spk_vol[1];
                // NOTE that the TAS57642 amps setup during boot seems to skip the actual speaker power on
                //      hence the addition of the amps_enable parameter
                // use reduced volume - from 0x48 to 0x80 - same reduction as for MAXs -24dB
                // change channel mapping - make a standard left/right pair
                // so 1st 2 channels are tweeters, 2nd 2 channels are woofers
                cs_8409_setup_amp_tas576(codec, 0xdc, vol, 0x01, amps_enable);
                cs_8409_setup_amp_tas576(codec, 0xde, vol, 0x03, amps_enable);
                // use reduced volume - from 0xcf to 0x9f - same reduction as for MAXs -24dB (0.5dB steps)
                // original mapping:
        }
        else {
                dev_warn(hda_codec_dev(codec), "UNKNOWN subsystem id 0x%08x",codec->core.subsystem_id);
        }
}

static void play_setup_amps34(struct hda_codec *codec)
{
        cs_8409_setup_amps34(codec, 1);
}

static void cs_8409_sync_converters_on(struct hda_codec *codec, int nullformat)
{

        struct hda_cvt_setup p2;
        struct hda_cvt_setup p3;

        // this stops streaming on nodes 0x2 and 0x3 by switching to stream index 0
        // then updates vendor node coef index 0x0017 twice
        // first with 0x1 for node 0x2 and then with 0x2 for node 0x3
        // giving a final 0x3
        // then sets up ready for streaming again

        // so coef index 0x17 is likely turning on the TDM stream

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001); // 0x04770301

        // remove normal channel mapping

        //retval = snd_hda_codec_read_check(codec, 0x02, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000010, 2714); // 0x002f0600
        //retval = snd_hda_codec_read(codec, 0x02, 0, AC_VERB_GET_CONV, 0x00000000); // 0x002f0600


        cs_8409_save_and_clear_stream_format(codec, 0x02, &p2);


        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0017, 0x0001, 0xffff, 0x00000000, 0, 0 ); // coef write mask 2716


        //retval = snd_hda_codec_read_check(codec, 0x03, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000012, 2722); // 0x003f0600
        //retval = snd_hda_codec_read(codec, 0x03, 0, AC_VERB_GET_CONV, 0x00000000); // 0x003f0600


        cs_8409_save_and_clear_stream_format(codec, 0x03, &p3);


        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0017, 0x0003, 0xffff, 0x00000001, 0, 0 ); // coef write mask 2724


        // and reset back to normal channel mapping


        if (nullformat)
        {
                snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x00270600
                snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000002); // 0x00270602
        }
        else
        {
                cs_8409_update_from_save_stream_format(codec, 0x02, &p2, 1, 0);
                cs_8409_update_from_save_stream_format(codec, 0x03, &p3, 1, 0);
        }
}


static void play_sync_converters_on(struct hda_codec *codec)
{
        cs_8409_sync_converters_on(codec, 0);
}


static void cs_8409_setup_amp_max(struct hda_codec *codec, int amp_address, int amp_volume, int channel)
{

        // NOTA BENE - reduced volume from 0x01 to 0x30 - seems to fit with linux levels much better
        // this is semi arbitrary - just hears about OK - not based on rational analysis of amp gains


        // HPFDCBlocker new as of June 2019


        cs_8409_vendor_i2cWrite(codec, amp_address, 0x001c, 0x0001, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0010, 0x0008, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0014, 0x00e4, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0015, (1<<channel), 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0016, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0018, channel, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0019, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x002d, amp_volume, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x002e, 0x0005, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x004a, 0x0021, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x004d, 0x0007, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0055, 0x0034, 0); // snd_hda
        cs_8409_vendor_i2cRead(codec, amp_address, 0x0011, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0011, 0x0007, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0009, 0x003f, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x000a, 0x007f, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x000f, 0x000e, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0050, 0x0001, 0); // snd_hda

}

static void cs_8409_setup_amp_ssm3(struct hda_codec *codec, int amp_address, int amp_volume, int channel)
{


        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0005, channel, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0001, 0x0011, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0003, amp_volume, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0004, 0x0051, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, amp_address, 0x0002, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0002, 0x0032, 1); // snd_hda
        cs_8409_vendor_i2cRead(codec, amp_address, 0x0002, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0002, 0x0032, 1); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0000, 0x0000, 1); // snd_hda

}

static void cs_8409_setup_amp_tas576(struct hda_codec *codec, int amp_address, int amp_volume, int channel, int amp_enable)
{

        // this data from the TAS5760md spec sheet (closest one I can find)
        // there are a number of inconsistencies
        // first - the MAX/SSM amps are mono amps but the TAS5760md seems to be a stereo amp
        // (there is a PBTL mode which can use both amps to drive a single speaker which
        //  may be whats going on - now this can be set in hardware but its does not appear to be done in software)
        // - note that the HDA node setup seems to be 4 channel audio as 2 left channels (node 0x02) and 2 right channels (0x03)
        // hence 4 mono amps required
        // some regs seem valid - others not
	// reg 0x01 does seem to be the power control and is used to enable/disable the amps and values are consistent
	// reg 0x04 is labelled the Left Volume but there are no reg 0x05 Right Volume setup calls at all
        // reg 0x03 is labelled Volume Control and the Fade may be right
        // but the low order mute bits dont make sense - simply seems to index the amps ie 0,1,2,3
        // - which according to tas5760 docs would be no mute, mute left, mute right, mute all
        // what makes more sense is that its indexing the individual channels of the 4 channel TDM stream
        // so yes I think this is being used in PBTL mode to drive a single speaker with reg 0x04 being
        // the volume control and reg 0x03 low order bits determining which channel to use

        // NOTE that the TAS57642 amps setup during boot seems to skip the actual speaker power on
        //      hence the addition of the amp_enable parameter


        // here we have read/write pairs suggesting this is done as masked i2c writes
        // but we have no idea what the masks are

        cs_8409_vendor_i2cRead(codec, amp_address, 0x0002, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0002, 0x0044, 0); // snd_hda
        cs_8409_vendor_i2cRead(codec, amp_address, 0x0003, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0003, 0x0080|channel, 0); // snd_hda
        cs_8409_vendor_i2cRead(codec, amp_address, 0x0006, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0006, 0x0055, 0); // snd_hda
        cs_8409_vendor_i2cRead(codec, amp_address, 0x0008, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0008, 0x0018, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0004, amp_volume, 0); // snd_hda
        cs_8409_vendor_i2cRead(codec, amp_address, 0x0013, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0013, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cRead(codec, amp_address, 0x0002, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0002, 0x0044, 0); // snd_hda


        if (amp_enable)
        {
                cs_8409_vendor_i2cRead(codec, amp_address, 0x0001, 0); // snd_hda
                cs_8409_vendor_i2cWrite(codec, amp_address, 0x0001, 0x00fd, 0); // snd_hda
        }
}


static void cs_8409_sync_converters_off(struct hda_codec *codec, int nullformat)
{

        struct hda_cvt_setup p2;
        struct hda_cvt_setup p3;

        // this stops streaming on nodes 0x2 and 0x3 by switching to stream index 0
        // then updates vendor node coef index 0x0017 twice
        // first with 0x2 for node 0x1 and then with 0x0 for node 0x2
        // giving a final 0x0
        // then sets up ready for streaming again

        // so coef index 0x17 is likely turning off the TDM stream

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001); // 0x04770301

        // remove normal channel mapping

        //retval = snd_hda_codec_read_check(codec, 0x02, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000010, 4); // 0x002f0600
        //retval = snd_hda_codec_read(codec, 0x02, 0, AC_VERB_GET_CONV, 0x00000000); // 0x002f0600


        cs_8409_save_and_clear_stream_format(codec, 0x02, &p2);

        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0017, 0x0002, 0xffff, 0x00000003, 0, 0 ); // coef write mask 6

        //retval = snd_hda_codec_read_check(codec, 0x03, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000012, 12); // 0x003f0600
        //retval = snd_hda_codec_read(codec, 0x03, 0, AC_VERB_GET_CONV, 0x00000000); // 0x003f0600


        cs_8409_save_and_clear_stream_format(codec, 0x03, &p3);

        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0017, 0x0000, 0xffff, 0x00000002, 0, 0 ); // coef write mask 14

        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0017, 0x0000, 0x00000000, 0 ); //   coef read 20
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0018, 0x0000, 0x00000000, 0 ); //   coef read 24

        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0001, 0x0220, 0xffff, 0x00000220, 0, 0 ); // coef write mask 28

        // and reset back to normal channel mapping


        if (nullformat)
        {
                snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x00270600
                snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x00370602
        }
        else
        {
                cs_8409_update_from_save_stream_format(codec, 0x02, &p2, 1, 0);
                cs_8409_update_from_save_stream_format(codec, 0x03, &p3, 1, 0);
        }
}


static void playstop_sync_converters_off(struct hda_codec *codec)
{
        cs_8409_sync_converters_off(codec, 0);
}


static void cs_8409_disable_amp_max(struct hda_codec *codec, int amp_address);

static void cs_8409_disable_amp_ssm3(struct hda_codec *codec, int amp_address);


static void cs_8409_disable_amp_tas576_amp0(struct hda_codec *codec);
static void cs_8409_disable_amp_tas576_amp1(struct hda_codec *codec);
static void cs_8409_disable_amp_tas576_amp2(struct hda_codec *codec);
static void cs_8409_disable_amp_tas576_amp3(struct hda_codec *codec);

static void cs_8409_disable_amps12(struct hda_codec *codec)
{
        if (codec->core.subsystem_id == 0x106b3900) {
                cs_8409_disable_amp_max(codec, 0x64);
                cs_8409_disable_amp_max(codec, 0x62);
        }
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {
                cs_8409_disable_amp_ssm3(codec, 0x28);
                cs_8409_disable_amp_ssm3(codec, 0x2a);
        }
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {
                cs_8409_disable_amp_tas576_amp0(codec);
                cs_8409_disable_amp_tas576_amp1(codec);
        }
        else {
                dev_warn(hda_codec_dev(codec), "UNKNOWN subsystem id 0x%08x",codec->core.subsystem_id);
        }
}

static void playstop_disable_amps12(struct hda_codec *codec)
{
        cs_8409_disable_amps12(codec);
}

static void cs_8409_disable_TDM_proper_amps12(struct hda_codec *codec)
{
        int ret_coef71 = 0;
        int new_coef71 = 0;

        // this seems to be setup for node 0x02 chain - which seems to use node 0x24 and amps 0x64 and 0x62 (or 0x28 and 0x2a)

        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0019, 0x0000, 0x00000800, 0 ); //   coef read 341
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0019, 0x8800, 0x00000000, 0 ); //   coef write 345
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001a, 0x0000, 0x00000820, 0 ); //   coef read 349
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x001a, 0x8820, 0x00000000, 0 ); //   coef write 353


        tdm_in_use(codec, 30);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x006b, 0x001f, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 370

        ret_coef71 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0071, 0x0000, 0x0000400f, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef read 374

        new_coef71 = (ret_coef71 & 0xffff);
        myprintk_dbg("snd_hda_intel: masked cs_8409_disable_TDM_proper_amps12 coef 0x71 update 0x%04x 0x%04x \n", ret_coef71, new_coef71);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0071, new_coef71, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 378

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  write verb 381
}


static void cs_8409_disable_TDM_amps12(struct hda_codec *codec)
{
        int retval;

        cs_8409_disable_TDM_proper_amps12(codec);


        // set to defaults and disable output
        // note here we really reset to 0 format in addition to stream id 0/channel id 0

        // note this means the cached stream data in the hda_cvt_setup struct will now be inconsistent
        // we need to ensure any further stream format re-update MUST be a forced update
        // still not clear if should be calling eg __snd_hda_codec_cleanup_stream

        snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x00270600

        snd_hda_codec_write(codec, 0x02, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000); // 0x00220000

        //retval = snd_hda_codec_read_check(codec, 0x24, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000040, 387); // 0x024f0700
        retval = snd_hda_codec_read(codec, 0x24, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000); // 0x024f0700
        snd_hda_codec_write(codec, 0x24, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02470700

}

static void playstop_disable_TDM_amps12(struct hda_codec *codec)
{
        cs_8409_disable_TDM_amps12(codec);
}

static void cs_8409_disable_amps34(struct hda_codec *codec)
{
        if (codec->core.subsystem_id == 0x106b3900) {
                cs_8409_disable_amp_max(codec, 0x74);
                cs_8409_disable_amp_max(codec, 0x72);
        }
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {
                cs_8409_disable_amp_ssm3(codec, 0x2c);
                cs_8409_disable_amp_ssm3(codec, 0x2e);
        }
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {
                cs_8409_disable_amp_tas576_amp2(codec);
                cs_8409_disable_amp_tas576_amp3(codec);
        }
        else {
                dev_warn(hda_codec_dev(codec), "UNKNOWN subsystem id 0x%08x",codec->core.subsystem_id);
        }
}

static void playstop_disable_amps34(struct hda_codec *codec)
{
        cs_8409_disable_amps34(codec);
}


static void cs_8409_disable_TDM_proper_amps34(struct hda_codec *codec)
{
        int ret_coef1 = 0;
        int new_coef1 = 0;

        // AppleHDATDMBusManagerCS8409::disableTDMPath
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001b, 0x0000, 0x00000840, 0 ); //   coef read 694
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x001b, 0x8840, 0x00000000, 0 ); //   coef write 698
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x001c, 0x0000, 0x00000860, 0 ); //   coef read 702
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x001c, 0x8860, 0x00000000, 0 ); //   coef write 706

        // AppleHDATDMBusManagerCS8409::disableTDMPath
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0082, 0x0000, 0x5400, 0x00005401, 0x0001, 0 ); // coef write mask 710

        // AppleHDATDMBusManagerCS8409::disableTDMPath
        ret_coef1 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0001, 0x0000, 0x00000220, 0 ); //   coef read 716

        new_coef1 = (ret_coef1 & 0xffdf); // clear out 0x20 bit
        myprintk_dbg("snd_hda_intel: masked cs_8409_disable_TDM_proper_amps34 coef 0x01 update 0x%04x 0x%04x \n", ret_coef1, new_coef1);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0001, new_coef1, 0x00000000, 0 ); //   coef write 720

        // AppleHDATDMBusManagerCS8409::setupTDMPath or disableTDMPath calls AppleHDATDMBusManagerCS8409::configureTDMUR
        // AppleHDATDMBusManagerCS8409::configureTDMUR only place calls this
        // this is AppleHDATDMBusManagerCS8409::tdmInUse
        // which reads from 0x19 to 0x57 in a loop if the snd_hda_coef_item returns 0 till the read value
        // does not have the word sign bit set (ie 0x8000) or finish all 0x57

        // ....

        tdm_in_use(codec, 40);


        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0071, 0x0000, 0x00000000, 0 ); //   coef write 977

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00000000);

}

static void cs_8409_disable_TDM_amps34(struct hda_codec *codec)
{
        int retval;

        cs_8409_disable_TDM_proper_amps34(codec);


        // set to defaults and disable output
        // note here we really reset to 0 format in addition to stream id 0/channel id 0

        // note this means the cached stream data in the hda_cvt_setup struct will now be inconsistent
        // we need to ensure any further stream format re-update MUST be a forced update
        // still not clear if should be calling eg __snd_hda_codec_cleanup_stream

        snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x00370600

        snd_hda_codec_write(codec, 0x03, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000); // 0x00320000

        //retval = snd_hda_codec_read_check(codec, 0x25, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000040, 986); // 0x025f0700
        retval = snd_hda_codec_read(codec, 0x25, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000); // 0x025f0700
        snd_hda_codec_write(codec, 0x25, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02570700

}

static void playstop_disable_TDM_amps34(struct hda_codec *codec)
{
        cs_8409_disable_TDM_amps34(codec);
}


static void cs_8409_disable_amp_max(struct hda_codec *codec, int amp_address)
{

        // interrupt read/state read new as of June 2019


        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0050, 0x0000, 0); // snd_hda
        cs_8409_vendor_i2cRead(codec, amp_address, 0x0003, 0); // snd_hda
        cs_8409_vendor_i2cRead(codec, amp_address, 0x0004, 0); // snd_hda
        cs_8409_vendor_i2cRead(codec, amp_address, 0x000c, 0); // snd_hda

}


static void cs_8409_disable_amp_ssm3(struct hda_codec *codec, int amp_address)
{


        cs_8409_vendor_i2cWrite(codec, amp_address, 0x0000, 0x0001, 1); // snd_hda

}


static void cs_8409_disable_amp_tas576_amp0(struct hda_codec *codec)
{


        cs_8409_vendor_i2cRead(codec, 0xd8, 0x0001, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xd8, 0x0001, 0x00fc, 0); // snd_hda

}

static void cs_8409_disable_amp_tas576_amp1(struct hda_codec *codec)
{


        cs_8409_vendor_i2cRead(codec, 0xda, 0x0001, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xda, 0x0001, 0x00fc, 0); // snd_hda

}

static void cs_8409_disable_amp_tas576_amp2(struct hda_codec *codec)
{


        cs_8409_vendor_i2cRead(codec, 0xdc, 0x0001, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xdc, 0x0001, 0x00fc, 0); // snd_hda

}

static void cs_8409_disable_amp_tas576_amp3(struct hda_codec *codec)
{


        cs_8409_vendor_i2cRead(codec, 0xde, 0x0001, 0); // snd_hda
        cs_8409_vendor_i2cWrite(codec, 0xde, 0x0001, 0x00fc, 0); // snd_hda

}


static void cs_8409_inputs_power_nids_on(struct hda_codec *codec)
{

        struct cs8409_apple_spec *spec = codec->spec;

        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 2785); // 0x022f0500
        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 2786); // 0x023f0500

        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D0);
        hda_set_node_power_state(codec, spec->linein_amp_nid, AC_PWRST_D0);

}

static void cs_8409_inputs_power_nids_off(struct hda_codec *codec)
{

        struct cs8409_apple_spec *spec = codec->spec;

        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 10741); // 0x022f0500
        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 10742); // 0x023f0500

        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D3);
        hda_set_node_power_state(codec, spec->linein_amp_nid, AC_PWRST_D3);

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

static void cs_8409_headplay_real(struct hda_codec *codec);

static void cs_8409_headcapture_real(struct hda_codec *codec);


static int cs_8409_boot_setup_real(struct hda_codec *codec)
{
        int headset_on_boot = 0, retval;

        struct cs8409_apple_spec *spec = codec->spec;


        mycodec_info(codec, "command cs_8409_boot_setup_real start\n");


        setup_reset_and_clear(codec);

        // read parameters from all nodes - excluding VirtualWidgets

        // the loop over node counts calls AppleHDAWidgetFactory::createAppleHDAWidget(DevIdStruct*)
        // which Im assuming calls the initForNodeID functions

        init_read_all_nodes(codec);

        read_vendor_node(codec);


        init_read_coefs(codec);


        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001); // 0x04770301

        read_virtual_widgets(codec);

        init_for_node_vendor(codec);

        // this is determineSpeakerID
        // this does not make sense - this just checks GPIO pin(s)??

        determine_speaker_id(codec);


        // why is this commented??
        //setup_jack_pin_config(codec);

        enable_i2c(codec);

        if (codec->core.subsystem_id == 0x106b3900) {
                enable_GPIforUR(codec, 0x5);
        }
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {
                enable_GPIforUR(codec, 0xd);
        }
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {
                enable_GPIforUR(codec, 0xd);
        }
        else {
                dev_warn(hda_codec_dev(codec), "UNKNOWN subsystem id 0x%08x",codec->core.subsystem_id);
        }


        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001); // 0x04770301
        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001); // 0x04770301


        if (codec->core.subsystem_id == 0x106b3900) {
                cs42l83_external_control_GPIO(codec, 0x7);
        }
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {
                cs42l83_external_control_GPIO(codec, 0xf);
        }
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {
                cs42l83_external_control_GPIO(codec, 0xf);
        }
        else {
                dev_warn(hda_codec_dev(codec), "UNKNOWN subsystem id 0x%08x",codec->core.subsystem_id);
        }

        // we have confirmed that the disabling all the cs42l83 setup does not affect the amps

        cs42l83_reset(codec);


        if (codec->core.subsystem_id == 0x106b3900) {
                cs42l83_external_control_GPIO(codec, 0x7);
        }
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {
                cs42l83_external_control_GPIO(codec, 0xf);
        }
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {
                cs42l83_external_control_GPIO(codec, 0xf);
        }
        else {
                dev_warn(hda_codec_dev(codec), "UNKNOWN subsystem id 0x%08x",codec->core.subsystem_id);
        }

        cs42l83_device_id(codec);

        cs42l83_inithw(codec);


        if (codec->core.subsystem_id == 0x106b3900) {
                //setup_amps_reset(codec);
                setup_amps_reset_i2c_max(codec);
        }
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {
                //setup_amps_reset_i2c_ssm3
                setup_amps_reset_i2c_ssm3(codec);
        }
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {
                //setup_amps_reset(codec);
                setup_amps_reset_i2c_tas576(codec);
        }
        else {
                dev_warn(hda_codec_dev(codec), "UNKNOWN subsystem id 0x%08x",codec->core.subsystem_id);
        }


        //read_gpio_status(codec);

        retval = read_gpio_status_check(codec);


        cs42l83_mic_detect(codec);

        // apparently the imacs use an inverted circuit for physical sensing of jack being plugged in
        if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00)
                cs42l83_tip_sense(codec, 1);
        else
                cs42l83_tip_sense(codec, 0);

        cs42l83_plugin_interrupt_setup(codec);


        // should check here if have headphones plugged in
        // likely additional code here if we did boot with headphones plugged in
        retval = cs42l83_headphone_sense(codec);
        mycodec_info(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, ((retval & 0x80)?"plugged in":"not plugged in"));

        if ((retval & 0x80))
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real headphone ALREADY PLUGGED IN!!\n");
                // store for after init
                headset_on_boot = 1;
        }

        // cs_8409_intmike_format_setup_enable is done before we get a capture prepare
        // so we need to store some dummy initial setup
        // unlike OSX make it a stream id of 0
        // (note this only updates our local cached data - need a cs_8409_really_update_stream_format to actually update nid)
        cs_8409_store_stream_format(codec, spec->intmike_adc_nid, 0, 0x4031);

        //setup_intmike_nid(codec);
        cs_8409_intmike_format_setup_enable(codec, 0x4031, 1);
        cs_8409_intmike_volume_setup(codec, 0x27);
        cs_8409_intmike_stream_on_nid(codec);

        //setup_intmike_format_resetup(codec);
        cs_8409_really_update_stream_format(codec, spec->intmike_adc_nid, 1, 0, 0);

        //setup_linein_nid(codec);
        cs_8409_linein_volume_setup(codec, 0x27);
        cs_8409_linein_format_setup_disable(codec);

        //setup_intmike_stream_conn_off_nid(codec);
        cs_8409_intmike_stream_conn_off(codec);

        //setup_linein_stream_conn_off_nid(codec);
        cs_8409_linein_stream_conn_off(codec);

        //setup_intmike_stream_off_nid(codec);
        cs_8409_intmike_stream_off_nid(codec);

        //setup_linein_stream_off_nid(codec);
        cs_8409_linein_stream_off_nid(codec);

        //setup_intmike_vol1(codec);
        cs_8409_intmike_volume_mute_nouse(codec);

        //setup_linein_vol1(codec);
        cs_8409_linein_volume_mute_nouse(codec);

        //setup_intmike_vol2(codec);
        cs_8409_intmike_volume_unmute_nouse(codec);

        //setup_linein_vol2(codec);
        cs_8409_linein_volume_unmute_nouse(codec);

        if (headset_on_boot)
        {
                // so the big question is what to do about unsolicited responses
                // should we disable them in this boot section
                // and if so when should we re-enable them
                // I suspect at some point the code for headset already plugged in
                // switches to unsolicited response code

                // so I think we need to enable unsol response at this stage and block it till end of this function
                // - because we seem to get an UNSOL response in the middle of this code
                spec->block_unsol = 1;

                // Im guessing the following code should be done explicitly
                // because we have not seen a cs42l83_read_status_and_clear_interrupt/cs42l83_disambiguate_ur_from_int

                // for some reason the stream id is set to 0 here
                cs43l83_headset_amp_format_setup(codec, 0, 0);

                //#2880: cs42l83_configure_int_mclk
                //#3152: cs42l83_power_onoff
                //#3216: cs42l83_configure_serial_port
                //#3376: cs42l83_output_set_input_sample_rate
                //#3504: cs42l83_setup_audio_output
                //#3680: cs42l83_buffers_onoff

                // this is essentially from cs42l83_headset_play_setup_on

                cs42l83_configure_int_mclk(codec);

                cs42l83_power_onoff(codec, 1);

                cs42l83_configure_serial_port(codec);


                cs42l83_output_set_input_sample_rate(codec);

                cs42l83_setup_audio_output(codec);

                               // headset_setup_SPDIF_output(codec); - presumably if is SPDIF setup

                cs42l83_buffers_onoff(codec, 1);


                // so we seem to get an UNSOL response at this point
                // - Im thinking we need to store this response


                // and now turn off - this is now cs42l83_headset_disable

                //#3698: cs42l83_buffers_onoff
                //#3714: cs42l83_headset_power_off

                cs42l83_buffers_onoff(codec, 0);

                cs42l83_power_onoff(codec, 0);

                cs_8409_headset_amp_format_setup_disable(codec, 1);


                // and back on again
                // we dont set stream id, do full TDM setup and not enable the pin
                // then set stream id, turn on pin but partial TDM setup
                cs43l83_headset_amp_format_setup(codec, 0, 1);
                cs43l83_headset_amp_format_setup(codec, 1, 0);

                //#3920: cs42l83_configure_int_mclk
                //#4192: cs42l83_power_onoff
                //#4256: cs42l83_configure_serial_port
                //#4416: cs42l83_output_set_input_sample_rate
                //#4544: cs42l83_setup_audio_output
                //#4720: cs42l83_buffers_onoff

                // this is essentially from cs42l83_headset_play_setup_on

                cs42l83_configure_int_mclk(codec);

                cs42l83_power_onoff(codec, 1);

                cs42l83_configure_serial_port(codec);


                cs42l83_output_set_input_sample_rate(codec);

                cs42l83_setup_audio_output(codec);

                               // headset_setup_SPDIF_output(codec); - presumably if is SPDIF setup

                cs42l83_buffers_onoff(codec, 1);


                //#4738: cs42l83_headphone_sense

                // this may be the same as one of the multiple headphone sense calls seen if no headset plugged in

                retval = cs42l83_headphone_sense(codec);
                mycodec_info(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, ((retval & 0x80)?"plugged in":"not plugged in"));

                if ((retval & 0x80))
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real headphone still plugged in!!\n");

                        cs_8409_check_status(codec, 10, 10);

                        // we need to update headset_phase so we dont ignore headset unsol responses in the following call
                        spec->headset_phase = 1;
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot headphone REMOVED - UNIMPLEMENTED!!\n");
                }

                // this is what happens in the OSX log
                cs_8409_external_device_unsolicited_response(codec, 1, 0);

                // so now just going to continue with the logged boot code
                // we get a lot of checks the headset is still plugged in
                // Im assuming if these detect the headset has been removed other things may happen
                // - this would likely be setting up the amps

                retval = cs42l83_headphone_sense(codec);
                mycodec_info(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, ((retval & 0x80)?"plugged in":"not plugged in"));

                if ((retval & 0x80))
                {
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot headphone REMOVED 2 - UNIMPLEMENTED!!\n");
                }

                retval = cs42l83_headphone_sense(codec);
                mycodec_info(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, ((retval & 0x80)?"plugged in":"not plugged in"));

                if ((retval & 0x80))
                {
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot headphone REMOVED 3 - UNIMPLEMENTED!!\n");
                }

                retval = cs42l83_headphone_sense(codec);
                mycodec_info(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, ((retval & 0x80)?"plugged in":"not plugged in"));

                if ((retval & 0x80))
                {
                        //#5328: cs42l83_headset_button_detect_interrupts_off
                        //#5392: cs42l83_headset_set_hpout_clamp_disable

                        // these 2 functions seem to be this function
                        // - additional code is setting jack_present and an msleep
                        cs_8409_plugin_handle_detect(codec);
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot headphone REMOVED 4 - UNIMPLEMENTED!!\n");
                }

                retval = cs42l83_headphone_sense(codec);
                mycodec_info(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, ((retval & 0x80)?"plugged in":"not plugged in"));

                if ((retval & 0x80))
                {
                        // so there are 4 gpio status reads here
                        // why 4??
                        retval = read_gpio_status_check(codec);

                        retval = read_gpio_status_check(codec);

                        retval = read_gpio_status_check(codec);

                        retval = read_gpio_status_check(codec);
                }
                else
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot headphone REMOVED 5 - UNIMPLEMENTED!!\n");
                }

                // the cs_8409_plugin_complete_detect function seems to encapsulate what happens next
                // - this functions ends with initiating headset detection
                //#5551: cs42l83_headphone_sense
                //#5567: cs42l83_complete_jack_detect
                //#5631: cs42l83_power_hs_bias_on
                //#5727: cs42l83_enable_hs_auto_int_on
                //#5759: cs42l83_unplug_interrupt_setup
                //#5807: cs42l83_set_hpout_pulldown_off
                //#5839: cs42l83_headset_detect_on

                cs_8409_plugin_complete_detect(codec, 1);

                // use new function to wait for the interrupt
                retval = cs_8409_wait_for_interrupt(codec, 1, 10);

                if (retval)
                        cs_8409_external_device_unsolicited_response(codec, 1, 1);
                else
                        dev_warn(hda_codec_dev(codec), "cs_8409_boot_setup_real boot - headset detect - FAILED TO GET INTERRUPT!!\n");

                // it does appear we assume no buttons if no mike

                if (spec->have_mike)
                {
                        dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot - end of headset detect - ready for button detect\n");

                        // use new function to wait for the interrupt
                        retval = cs_8409_wait_for_interrupt(codec, 4, 20);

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


                //#9273: cs42l83_headphone_sense

                retval = cs42l83_headphone_sense(codec);
                mycodec_info(codec, "cs_8409_boot_setup_real headphone sense 0x%x %s\n", retval, ((retval & 0x80)?"plugged in":"not plugged in"));

                if ((retval & 0x80))
                {
                        // as the following relates to the headset mike
                        // Im guessing we should only do it if we have a mike
                        // spec->have_mike should have been set above
                        // by the unsol response function cs_8409_headset_type_detect_event

                        if (spec->have_mike)
                        {
                                cs_8409_intmike_linein_disable(codec);

                                cs42l83_headset_mike_format_setup_enable(codec, 0, 1);

                                cs42l83_input_set_output_sample_rate(codec);

                                cs42l83_mike_setup_audio_input(codec);

                                cs42l83_mike_enable(codec);

                                cs42l83_headset_mike_pin_enable(codec);

                                // note that this is just telling Alsa the input source has changed
                                // - no changes to audio setup at all
                                switch_input_src(codec);


                                //#10040:  cs_8409_headset_mike_buttons_enable
                                //#10040: cs42l83_configure_headset_button_interrupts
                                //#10088: cs42l83_enable_hsbias_auto_clamp_off2
                                //#10136: cs42l83_enable_hsbias_auto_clamp_on3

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


                spec->block_unsol = 0;

                dev_dbg(hda_codec_dev(codec), "cs_8409_boot_setup_real boot CURRENT IMPLEMENTATION END!!\n");

        }
        else
        {

                // NOTE - OSX sets a stream format here but a null (ie 0) stream id
                //        on linux we set the OSX format - it will be updated with actual stream format later

                //setup_TDM_6462(codec);
                cs_8409_setup_TDM_amps12(codec, 1, 1);

                //amps_enable2_6462(codec);
                cs_8409_setup_amps12(codec, 0);

                //setup_TDM_7472(codec);
                cs_8409_setup_TDM_amps34(codec,  1);

                //amps_enable2_7472(codec);
                cs_8409_setup_amps34(codec, 0);

                //sync_converters(codec);
                cs_8409_sync_converters_on(codec, 1);


                //sync_converters1(codec);
                cs_8409_sync_converters_off(codec, 1);

                //amps_disable_6462(codec);
                cs_8409_disable_amps12(codec);

                //putative_tdm_disable_6462(codec);
                cs_8409_disable_TDM_amps12(codec);

                //amps_disable_7472(codec);
                cs_8409_disable_amps34(codec);

                //putative_tdm_disable_7472(codec);
                cs_8409_disable_TDM_amps34(codec);


                // I think Im going to disable the following as we appear to have a stream id here
                // but under linux we do not have a stream at all at this boot stage

                if (0)
                {

                        // this is not quite correct - cs_8409_setup_TDM_amps12 will write a null stream id etc
                        // but the actual logged version does not - although does update format
                        // this may be because Apple is caching the stream format/id similar to linux and
                        // at this point we have already set a null stream id - but because the above disable also
                        // cleared the format we get a re-setup of the the format
                        //putative_enable1_TDM_6462(codec);
                        cs_8409_setup_TDM_amps12(codec, 1, 1);

                        //amps_disable2_6462(codec);
                        cs_8409_disable_amps12(codec);

                        // see above notes for putative_enable1_TDM_6462
                        //putative_enable1_TDM_7472(codec);
                        cs_8409_setup_TDM_amps34(codec, 1);

                        //amps_disable2_7472(codec);
                        cs_8409_disable_amps34(codec);

                        // so this does not set the channel id for node 0x03 to 0x2 but cs_8409_sync_converters_on does
                        // is this significant??
                        // does suggest this function reads the initial stream id then rewrites at the end
                        //sync_converters2(codec);
                        cs_8409_sync_converters_on(codec, 1);


                        // so this also not quite same - we actually have a stream id here on OSX
                        // but at the boot stage dont think we have this in linux
                        //enable2_TDM2_6462(codec);
                        cs_8409_setup_TDM_amps12(codec, 1, 1);


                        //amps_enable2_6462(codec);
                        cs_8409_setup_amps12(codec, 0);

                        // see above
                        //enable2_TDM2_7472(codec);
                        cs_8409_setup_TDM_amps34(codec, 1);

                        //amps_enable2_7472(codec);
                        cs_8409_setup_amps34(codec, 0);

                        //sync_converters3(codec);
                        cs_8409_sync_converters_on(codec, 1);


                        // I dont get this - sync_converters3 sets the stream id/channel id to non-zero
                        // but here when we read the stream id/channel id its 0??
                        //sync_converters4(codec);
                        cs_8409_sync_converters_off(codec, 1);

                        //amps_disable3_6462(codec);
                        cs_8409_disable_amps12(codec);

                        //putative_disable3_TDM_6462(codec);
                        cs_8409_disable_TDM_amps12(codec);

                        //amps_disable3_7472(codec);
                        cs_8409_disable_amps34(codec);

                        //putative_disable3_TDM_7472(codec);
                        cs_8409_disable_TDM_amps34(codec);
                }


                // this is best guess what these volume functions are doing
                // as from the log there is no change in output volume or muting
                // - but if already unmuted thats what you would expect

                //setup_mic_vol2(codec);

                //setup_intmike_vol3(codec);
                cs_8409_intmike_volume_unmute_nouse(codec);

                //setup_linein_vol3(codec);
                cs_8409_linein_volume_unmute_nouse(codec);


                //setup_mic_vol3(codec);

                //setup_intmike_vol4(codec);
                cs_8409_intmike_volume_unmute_nouse(codec);

                //setup_linein_vol4(codec);
                cs_8409_linein_volume_unmute_nouse(codec);


                //setup_mic_vol3(codec);
                //setup_input_power_nids_off(codec);
                cs_8409_inputs_power_nids_off(codec);


                //read_gpio_status1(codec);

                //read_gpio_status2(codec);

                //read_gpio_status3(codec);

                // why 3 reads here - they seem to return the exact same data each time
                retval = read_gpio_status_check(codec);

                retval = read_gpio_status_check(codec);

                retval = read_gpio_status_check(codec);


                retval = cs42l83_headphone_sense(codec);
                mycodec_info(codec, "cs_8409_boot_setup_real headphone sense 1 0x%x %s\n", retval, ((retval & 0x80)?"plugged in":"not plugged in"));


                //setup_mic_vol4(codec);

                //setup_intmike_vol5(codec);
                cs_8409_intmike_volume_unmute_nouse(codec);

                //setup_linein_vol5(codec);
                cs_8409_linein_volume_unmute_nouse(codec);

                //setup_mic_vol5(codec);

                //setup_intmike_vol6(codec);
                cs_8409_intmike_volume_unmute_nouse(codec);

                //setup_linein_vol6(codec);
                cs_8409_linein_volume_unmute_nouse(codec);

                retval = cs42l83_headphone_sense(codec);
                mycodec_info(codec, "cs_8409_boot_setup_real headphone sense 2 0x%x %s\n", retval, ((retval & 0x80)?"plugged in":"not plugged in"));


                retval = cs42l83_headphone_sense(codec);
                mycodec_info(codec, "cs_8409_boot_setup_real headphone sense 3 0x%x %s\n", retval, ((retval & 0x80)?"plugged in":"not plugged in"));

                //setup_intmike_nid1(codec);
                cs_8409_really_update_stream_format(codec, spec->intmike_adc_nid, 1, 0, 0);

                //setup_linein_vol7(codec);
                cs_8409_linein_volume_setup(codec, 0x27);

                //setup_linein_nid1(codec);
                cs_8409_linein_format_setup_disable(codec);

                //setup_intmike_stream_conn_off_nid1(codec);
                cs_8409_intmike_stream_conn_off(codec);

                //setup_linein_stream_conn_off_nid1(codec);
                cs_8409_linein_stream_conn_off(codec);

                //setup_intmike_stream_off_nid1(codec);
                cs_8409_intmike_stream_off_nid(codec);

                //setup_linein_stream_off_nid1(codec);
                cs_8409_linein_stream_off_nid(codec);


                //setup_intmike_vol10(codec);
                cs_8409_volume_set(codec, spec->intmike_adc_nid, 0x33);

                //setup_linein_vol10(codec);
                cs_8409_volume_set(codec, spec->linein_amp_nid, 0x33);
        }

        mycodec_info(codec, "command cs_8409_boot_setup_real end\n");

        return 0;
}


static void cs_8409_play_real(struct hda_codec *codec)
{
        int retval;
        struct cs8409_apple_spec *spec = codec->spec;


        // so I have seen an UNSOL response in cs_8409_playstop_real
        // which suggests need to block responses here
        spec->block_unsol = 1;


        mycodec_info(codec, "command cs_8409_play_real start");

        retval = snd_hda_codec_read_check(codec, 0x00, 0, AC_VERB_PARAMETERS, 0x00000000, 0x10138409, 1); // 0x000f0000

        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);


        play_setup_TDM_amps12(codec, 1);

        play_setup_amps12(codec);


        play_setup_TDM_amps34(codec);

        play_setup_amps34(codec);


        play_sync_converters_on(codec);


        cs_8409_perform_external_device_unsolicited_responses(codec);

        spec->block_unsol = 0;


        mycodec_info(codec, "command cs_8409_play_real end");

}


static void cs_8409_amps_disable_streaming(struct hda_codec *codec)
{
        mycodec_info(codec, "cs_8409_amps_disable_streaming start\n");

        playstop_sync_converters_off(codec);

        playstop_disable_amps12(codec);

        playstop_disable_TDM_amps12(codec);

        playstop_disable_amps34(codec);

        playstop_disable_TDM_amps34(codec);

        // for some reason Apple duplicates the amp disable here??

        playstop_disable_amps12(codec);

        playstop_disable_amps34(codec);


        mycodec_info(codec, "cs_8409_amps_disable_streaming end\n");
}

static void cs_8409_playstop_real(struct hda_codec *codec)
{
        struct cs8409_apple_spec *spec = codec->spec;


        // so I have seen an UNSOL response in cs_8409_playstop_real
        // which suggests need to block responses here
        spec->block_unsol = 1;


        mycodec_info(codec, "command cs_8409_playstop_real start");


        cs_8409_amps_disable_streaming(codec);


        if (!spec->capturing) {
                hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D3);

                // weird - why set the inputs to powered off when stop playing??
                cs_8409_inputs_power_nids_off(codec);
        }


        cs_8409_perform_external_device_unsolicited_responses(codec);

        spec->block_unsol = 0;


        mycodec_info(codec, "command cs_8409_playstop_real end");
}


static void cs_8409_capture_real(struct hda_codec *codec)
{
        int retval;
        struct cs8409_apple_spec *spec = codec->spec;


        // so I have seen an UNSOL response in cs_8409_playstop_real
        // which suggests need to block responses here
        spec->block_unsol = 1;


        mycodec_info(codec, "command cs_8409_capture_real start");

        retval = snd_hda_codec_read_check(codec, 0x00, 0, AC_VERB_PARAMETERS, 0x00000000, 0x10138409, 1); // 0x000f0000

        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);


        // NOTE - there are big ordering issues here
        //        - here we setup the speaker output before the internal mike
        //        - this maybe because Quicktime defaults to enabling play when recording
        //        unfortunately looks as tho linux tends to open the capture stream before the playback stream
        //        - so going to ignore this here


        cs_8409_inputs_power_nids_on(codec);

        cs_8409_intmike_format_setup_enable(codec, 0x4031, 0);

        cs_8409_intmike_volume_setup(codec, 0x27);
        cs_8409_intmike_stream_on_nid(codec);

        cs_8409_intmike_volume_unmute(codec);
        cs_8409_linein_volume_unmute(codec);

        // so here we get AMP_GAIN_MUTE setups but nothing changes
        // - so either this is a volume update with no change or unmute with no change
        // - which to do with??
        //cs_8409_intmike_volume_setup - (no change)
        //cs_8409_linein_volume_setup - (no change)


        cs_8409_perform_external_device_unsolicited_responses(codec);

        spec->block_unsol = 0;


        mycodec_info(codec, "command cs_8409_capture_real end");

}

static void cs_8409_intmike_stream_reset_nid_on(struct hda_codec *codec)
{

        struct cs8409_apple_spec *spec = codec->spec;

	// OK dont get this  - we turn the stream back on for the internal mike
	// - but assume pin is OK??
	// now think these 2 functions are resetting to original state - which happens
	// to be stream on for intmike and stream off for linein
	// NOT PROPERLY FUNCTIONAL YET!!!!!

//      retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000000, 23); // 0x022f0500
        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000010); // 0x02270610

}

static void cs_8409_linein_stream_reset_nid_off(struct hda_codec *codec)
{

        struct cs8409_apple_spec *spec = codec->spec;

	// OK dont get this  - we turn the stream off for the linein
	// - but assume pin is OK??

//      retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000000, 25); // 0x023f0500
        hda_set_node_power_state(codec, spec->linein_amp_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x02370600

}


static void cs_8409_capturestop_real(struct hda_codec *codec)
{
        struct cs8409_apple_spec *spec = codec->spec;


        // so I have seen an UNSOL response in cs_8409_playstop_real
        // which suggests need to block responses here
        spec->block_unsol = 1;


        mycodec_info(codec, "command cs_8409_capturestop_real start");


        cs_8409_intmike_stream_conn_off(codec);
        cs_8409_linein_stream_conn_off(codec);

        // this I think is re-setting to pre-capture state
        // THIS NEEDS FIXING!!!
        cs_8409_intmike_stream_reset_nid_on(codec);
        cs_8409_linein_stream_reset_nid_off(codec);


        cs_8409_intmike_volume_set(codec, 0x27);
        cs_8409_intmike_volume_mute(codec);

	// we also reset the pin - however no change to volume or unmute
	// so cant say if should just set unmute or set volume to 0
	// just choosing one
	cs_8409_volume_set(codec, spec->intmike_nid, 0x00);


        cs_8409_intmike_format_setup_disable(codec);


        cs_8409_linein_volume_set(codec, 0x27);
        cs_8409_linein_volume_mute(codec);

	// we also reset the pin - however no change to volume or unmute
	// so cant say if should just set unmute or set volume to 0
	// just choosing one
	cs_8409_volume_set(codec, spec->linein_nid, 0x00);


        cs_8409_linein_format_setup_disable(codec);


        cs_8409_inputs_power_nids_off(codec);


        // using Quicktime we get a play disable when we stop recording
        //cs_8409_sync_converters_off
        //cs_8409_disable_amps12
        //cs_8409_disable_TDM_amps12
        //cs_8409_disable_amps34
        //cs_8409_disable_TDM_amps34
        //cs_8409_disable_amps12
        //cs_8409_disable_amps34


        cs_8409_perform_external_device_unsolicited_responses(codec);

        spec->block_unsol = 0;


        mycodec_info(codec, "command cs_8409_capturestop_real end");
}


// this is the function which handles unsolicited responses
// - which seem to be enabled by default on the 8409 and set to be from GPIO pin 1
// which seems to be handling the cs42l83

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
                        mycodec_info(codec, "cs_8409_external_device_unsolicited_response - interrupt clear\n");
                        return;
                }

                mycodec_info(codec, "cs_8409_external_device_unsolicited_response - interrupt set\n");
        }

        // so retval_int is a bit shifted combination of a number of primary interrupt status registers

        retval_int = cs_8409_read_status_and_clear_interrupt(codec);

        // and ret_disambig is the same bit shifted combination of a number of primary interrupt mask registers

        ret_disambig = cs42l83_disambiguate_ur_from_int(codec);

        // move prints to after so not spaced by other prints

        codec_dbg(codec, "cs_8409_external_device_unsolicited_response - UNSOL interrupt 0x%08x\n",retval_int);

        codec_dbg(codec, "cs_8409_external_device_unsolicited_response - UNSOL disambig  0x%08x\n",ret_disambig);

        // determine masked interrupts

        int_masked = (ret_disambig & retval_int);

        codec_dbg(codec, "cs_8409_external_device_unsolicited_response - UNSOL masked    0x%08x\n",int_masked);

        // determine unmasked interrupts

        int_response = ((~ret_disambig) & retval_int);

        codec_dbg(codec, "cs_8409_external_device_unsolicited_response - UNSOL unmasked  0x%08x\n",int_response);

        intcnt = hweight_long(int_response);

        codec_dbg(codec, "cs_8409_external_device_unsolicited_response - UNSOL number interrupt actions %d\n", intcnt);


        // do we call a mapping function here??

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

        mycodec_info(codec, "cs_8409_check_status start\n");

        while (loopcnt < trycount)
        {
                retval = read_gpio_status_check(codec);

                codec_dbg(codec, "cs_8409_check_status - status 0x%08x\n",retval);

                msleep(msleeptim);

                loopcnt++;
        }
        mycodec_info(codec, "cs_8409_check_status end\n");
}

// another new function for booting with headset plugged in
// for some reason UNSOL responses seem disabled at the point of boot_setup_real we need this
static int cs_8409_wait_for_interrupt(struct hda_codec *codec, int msleeptim, int trycount)
{
        int retval = 0;
        int loopcnt = 0;

        mycodec_info(codec, "cs_8409_wait_for_interrupt start\n");

        while (loopcnt < trycount)
        {
                retval = read_gpio_status_check(codec);

                codec_dbg(codec, "cs_8409_wait_for_interrupt - status 0x%08x\n",retval);

                if ((retval & 0x01) != 0x01)
                {
                        mycodec_info(codec, "cs_8409_wait_for_interrupt - interrupt %d set\n",loopcnt);
                        return 1;
                }

                msleep(msleeptim);

                loopcnt++;
        }
        mycodec_info(codec, "cs_8409_wait_for_interrupt end\n");

        return 0;
}


static int cs42l83_read_status_and_clear_interrupt(struct hda_codec *codec);

static int cs_8409_read_status_and_clear_interrupt(struct hda_codec *codec)
{
        int retval = 0;
        int retint = 0;
        int last_retint = 0;
        int loopmax = 11;
        int loopcnt = 0;

        // AppleHDAFunctionGroupCS8409::readStatusAndClearInterrupt

        mycodec_info(codec, "cs_8409_read_status_and_clear_interrupt start\n");

        retval = read_gpio_status_check(codec);

        if ((retval & 0x01) == 0x01)
        {
                mycodec_info(codec, "cs_8409_read_status_and_clear_interrupt - interrupt %d clear\n",loopcnt);
                return 0;
        }

        // so this function causes an unsol response because of clearing the interrupt
        // what this means is we need to add a check in the unsol response callbacks
        // to ignore GPIO 1 changes from 0 to 1 - 1 seems to be the default
        // and a 1 to 0 transition means interrupt has been triggered

        while (1)
        {

                retint = cs42l83_read_status_and_clear_interrupt(codec);

                codec_dbg(codec, "cs_8409_read_status_and_clear_interrupt - UNSOL status 0x%08x\n",retint);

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

                last_retint = retint;

                // so this code definitely has a 10 IOSleep sleep call ie 10 ms
                // but from the logs it is much closer to 50 ms
                //usleeprange(10000,12000);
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

        // AppleHDATDM_CS42L83::readStatusAndClearInterrupt

        // so I think Ive finally figured whats going on with interrupts and the 8409
        // cs42l83 interrupts trigger a state change on GPIO pin 1 which is set to
        // trigger an Unsolicited Response (UR) (enableGPIforUR function)
        // so we get a UR from high(1) (default) to low(0) when the interrupt is set
        // plus a UR from low(0) to high(1) when the interrupt is cleared
        // interrupt clearing seems to be triggered by reading registers in this routine (hence the name)
        // Im now pretty certain 0x1b7b and 0x1b7c indicate which interrupt of
        // 0x1b79 and 0x1b7a (Detect Interrupt Mask 1 and Detect Interrupt Mask 2)
        // was triggered

        // Im suspecting the 0x1b7b (maybe 0x1b7c) which are undocumented
        // - the other registers seem to be flagged as status registers
        // 0x1b7b is listed in figure 4-45 as an interrupt register but otherwise undocumented!!

        // moved to above
        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);

        // note that a lot of i2cPagedRead followed by i2cPagedWrite are likely AppleHDATDMDevice::maskWriteReg
        // ie read from register and mask of bits and set certain bits without affecting others
        // we do not know the mask being used from the HDA commands!!

        // finally know what ASP refers to in lot of Cirrus docs - Audio Serial Port

        // register 0x1b7b - this is undocumented for 42l42 but labelled in fig 4-45 as Detect Interrupt 1 Status
        //                   Detect Interrupt 1 Status
        //                   value 0x40 (TIP_SENSE_PLUG interrupt from 0xa0 TIP_SENSE_PLUG unmasked)
        // register 0x1b7c - this is undocumented for 42l42 (reserved)
        //                   Detect Interrupt 2 Status
        //                   value 0x00 (none ie inverse of 0xff state of 0x1b7a)
        // register 0x1308 - Codec Interrupt Status
        //                   value 0x01 - Headset disabled, Powered down
        // register 0x1301 - ADC Overflow Interrupt Status
        // register 0x1302 - Mixer Interrupt Status
        // register 0x1303 - SRC Interrupt Status
        // register 0x1304 - ASP RX Interrupt Status
        // register 0x1305 - ASP TX Interrupt Status
        // register 0x130b - SRC Partial Lock Interrupt Status
        // register 0x130d - VP Monitor Interrupt Status
        // register 0x130e - PLL Lock Interrupt Status
        // register 0x130f - Tip/Ring Sense Plug/Unplug Interrupt Status
        //                   value 0x00


        mycodec_info(codec, "cs42l83_read_status_and_clear_interrupt start\n");

        // note that these functions contain power on/power off calls

        retval_det1 = cs_8409_vendor_i2cRead(codec, 0x90, 0x1b7b, 1); // snd_hda

        retval_det2 = cs_8409_vendor_i2cRead(codec, 0x90, 0x1b7c, 1); // snd_hda

        retval_cdc = cs_8409_vendor_i2cRead(codec, 0x90, 0x1308, 1); // snd_hda

        cs_8409_vendor_i2cRead(codec, 0x90, 0x1301, 1); // snd_hda

        cs_8409_vendor_i2cRead(codec, 0x90, 0x1302, 1); // snd_hda

        cs_8409_vendor_i2cRead(codec, 0x90, 0x1303, 1); // snd_hda

        cs_8409_vendor_i2cRead(codec, 0x90, 0x1304, 1); // snd_hda

        cs_8409_vendor_i2cRead(codec, 0x90, 0x1305, 1); // snd_hda

        cs_8409_vendor_i2cRead(codec, 0x90, 0x130b, 1); // snd_hda

        cs_8409_vendor_i2cRead(codec, 0x90, 0x130d, 1); // snd_hda

        cs_8409_vendor_i2cRead(codec, 0x90, 0x130e, 1); // snd_hda

        cs_8409_vendor_i2cRead(codec, 0x90, 0x130f, 1); // snd_hda


        mycodec_info(codec, "cs42l83_read_status_and_clear_interrupt end\n");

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

        // from AppleHDAFunctionGroupCS8409::externalDeviceUnsolicitedResponse

        // AppleHDATDM_CS42L83::disambiguateURfromINT

        hda_set_node_power_state(codec, codec->core.afg, AC_PWRST_D0);

        // register 0x1b79 - Detect Interrupt Mask 1
        //                   value 0xa0 TIP_SENSE_PLUG unmasked
        // register 0x1b7a - Detect Interrupt Mask 2
        //                   value 0xff all masked
        // register 0x131b - Codec Interrupt Mask
        //                   value 0x3 all masked

        mycodec_info(codec, "cs42l83_disambiguate_ur_from_int start\n");


        retval_det1 = cs_8409_vendor_i2cRead(codec, 0x90, 0x1b79, 1); // snd_hda

        retval_det2 = cs_8409_vendor_i2cRead(codec, 0x90, 0x1b7a, 1); // snd_hda

        retval_cdc = cs_8409_vendor_i2cRead(codec, 0x90, 0x131b, 1); // snd_hda

        mycodec_info(codec, "cs42l83_disambiguate_ur_from_int end\n");

        // there is a bunch of code here presumably figuring out what happened

        retval = 0;
        retval = ((retval_det1 & 0xff) << 16) | ((retval_det2 & 0xff) << 8) | (retval_cdc & 0xff);
        return retval;

}


static void cs42l83_set_power_state_on(struct hda_codec *codec, int instate)
{
        int retval;
        int loopcnt;

        mycodec_info(codec, "cs42l83_set_power_state_on start\n");

        // likely in AppleHDATDM_CS42L83::enable
        // (only place AppleHDATDM_CS42L83::setPowerState is called from is AppleHDATDM_CS42L83::enable)
        // AppleHDATDM_CS42L83::setPowerState

        // register 0x1101 - Power Down Control 1
        // register 0x130b - SRC Partial Lock Interrupt Status

        // seems to me this powers on either the input path ie mike (instate=1)
        // or output path ie headphones (instate=0)

        // I think that the use of cs_8409_vendor_i2cWriteMask means that we can
        // call this function multiple times and set both input and output power on
        // because only the bits in the mask are affected

//      codec headphone (digital in/audio out)


//      codec capture (audio in/digital out)


        if (instate)
        {
                // power setup for codec (0x01) and output (0x80)

                // this converts 0xfe to 0x7e (or 0x96 to 0x16)
                cs_8409_vendor_i2cWriteMask(codec, 0x90, 0x1101, 0x81, 0x0, 1); // snd_hda

                loopcnt = 0;
                while (loopcnt < 0x14)
                {
                        retval = cs_8409_vendor_i2cRead(codec, 0x90, 0x130b, 1); // snd_hda
                        if ((retval & 0x1) == 0x1)
                                break;
                        loopcnt++;
                        msleep(2);
                }

                // power setup for ADC (0x04)

                // this converts 0x7e to 0x7a (or 0x16 to 0x12)
                cs_8409_vendor_i2cWriteMask(codec, 0x90, 0x1101, 0x04, 0x0, 1); // snd_hda
        }
        else
        {
                // power setup for codec (0x01), input (0x40) and mixer (0x20)


                // this converts 0xfe to 0x9e
                cs_8409_vendor_i2cWriteMask(codec, 0x90, 0x1101, 0x61, 0x0, 1); // snd_hda

                loopcnt = 0;
                while (loopcnt < 0x14)
                {
                        retval = cs_8409_vendor_i2cRead(codec, 0x90, 0x130b, 1); // snd_hda
                        if ((retval & 0x4) == 0x4)
                                break;
                        loopcnt++;
                        msleep(2);
                }

                // power setup for headphone (0x08)


                // this converts 0x9e to 0x96
                cs_8409_vendor_i2cWriteMask(codec, 0x90, 0x1101, 0x08, 0x0, 1); // snd_hda

        }

        mycodec_info(codec, "cs42l83_set_power_state_on end\n");
}

static void cs42l83_headset_amp_setup_TDM_sample_rate(struct hda_codec *codec)
{


        // we need to use proper masked versions here - in particular for register 1 which seems to be enabling the Audio Serial Port
        // for the subsystems and bits 0x7f need to pass thro here

        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0001, 0x0200, 0x0380, 0x00000200, 0, 0 ); // coef write mask 25

        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0008, 0x0042, 0x0007, 0x00000040, 0, 0 ); // coef write mask 3898
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0007, 0x10ff, 0x01ff, 0x000010ff, 0, 0 ); // coef write mask 3904

}

static void cs42l83_headset_amp_setup_TDM_proper(struct hda_codec *codec, int full)
{
        int ret_coef0 = 0;
        int new_coef0 = 0;
        int ret_coef1 = 0;
        int new_coef1 = 0;
        int ret_coef71 = 0;
        int new_coef71 = 0;


        if (full)
        {
                ret_coef1 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0001, 0x0000, 0x00000200, 0 ); //   coef read 3810
                new_coef1 = (ret_coef1 & 0xffff); // not clear what this is setting - no difference between read and write so far
                                        // however if used in different places the actual value may be different
                myprintk_dbg("snd_hda_intel: masked cs42l83_headset_amp_setup_TDM_proper coef 0x01 update 0x%04x 0x%04x \n", ret_coef1, new_coef1);

                snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0001, new_coef1, 0x00000000, 3814 ); //   coef write 3814
        }

        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0015, 0xaaaa, 0xffff, 0x0000aaaa, 0, 0 ); // coef write mask 3819
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0014, 0x0100, 0xffff, 0x00000000, 0, 0 ); // coef write mask 3825

        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0029, 0x0000, 0x00008000, 0 ); //   coef read 3832
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0029, 0x0800, 0x00000000, 0 ); //   coef write 3836
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x002a, 0x0000, 0x00008000, 0 ); //   coef read 3840
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x002a, 0x0820, 0x00000000, 0 ); //   coef write 3844

        if (full)
        {
                ret_coef0 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0000, 0x0000, 0x00009000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef read 3848
                snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0000, 0xb000, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef write 3852
                snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0007, 0x0000, 0x000028ff, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef read 3856
                snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0007, 0x10ff, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef write 3860
                snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0000, 0xb000, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef write 3864
                // NOTA BENE - here we update from 0x9000 to 0xb000 - which is then never removed - even after unplugging headphones!!
                new_coef0 = ret_coef0 | 0x2000;
                snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0000, new_coef0, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::setupTDMPath  coef write 76

                snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0006, 0x8000, 0xffff, 0x00008000, 0, 0 ); // coef write mask 3868
                snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0008, 0x0040, 0xffff, 0x00000000, 0, 0 ); // coef write mask 3874

                snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0082, 0xa800, 0x0000, 0x00000001, 0xa801, 0 ); // coef write mask 3880

                snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0002, 0x0280, 0xffff, 0x00000280, 0, 0 ); // coef write mask 3886

                cs42l83_headset_amp_setup_TDM_sample_rate(codec);

                ret_coef1 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0001, 0x0000, 0x00000200, 0 ); //   coef read 3910

                new_coef1 = (ret_coef1 & 0xffff) | 0x40;
                myprintk_dbg("snd_hda_intel: masked cs42l83_headset_amp_setup_TDM_proper coef 0x01 update 0x%04x 0x%04x \n", ret_coef1, new_coef1);

                snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0001, new_coef1, 0x00000000, 0 ); //   coef write 3914
        }


        tdm_in_use(codec, 1);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x006c, 0x001f, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 3987


        ret_coef71 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0071, 0x0000, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef read 3991

        new_coef71 = (ret_coef71 & 0xffff) | 0x800f;
        myprintk_dbg("snd_hda_intel: masked play_setup_TDM_proper_full_headphone coef 0x71 update 0x%04x 0x%04x \n", ret_coef71, new_coef71);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0071, new_coef71, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 3995


        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  write verb 3998

}

static void cs43l83_headset_amp_format_setup(struct hda_codec *codec, int set_stream_id, int full)
{
        int retval;

        mycodec_info(codec, "cs43l83_headset_amp_format_setup set_stream_id %d full %d\n", set_stream_id, full);


        if (set_stream_id)
        {

                // using the stored stream parameters update nid 0x0a stream parameters
                // we have limited the allowed formats so should only have working formats here
                cs_8409_really_update_stream_format(codec, 0x0a, 1, 2, 0);
        } else {
               snd_hda_codec_write(codec, 0x0a, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x00a70600
        }

        cs42l83_headset_amp_setup_TDM_proper(codec, full);


        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 0); // 0x02cf0700

        snd_hda_codec_write(codec, 0x2c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x000000c0); // 0x02c707c0

}

static void cs_8409_headset_amp_disable_TDM_proper(struct hda_codec *codec, int full)
{
        int ret_coef1 = 0;
        int new_coef1 = 0;
        int ret_coef71 = 0;
        int new_coef71 = 0;

        // AppleHDATDMBusManagerCS8409::disableTDMPath
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0029, 0x0000, 0x00000800, 0 ); //   coef read 2411
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0029, 0x8800, 0x00000000, 0 ); //   coef write 2415
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x002a, 0x0000, 0x00000820, 0 ); //   coef read 2419
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x002a, 0x8820, 0x00000000, 0 ); //   coef write 2423

        if (full)
        {
                // AppleHDATDMBusManagerCS8409::disableTDMPath
                snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0082, 0x0000, 0xa800, 0x0000a801, 0x0001, 0 ); // coef write mask 2185

                // AppleHDATDMBusManagerCS8409::disableTDMPath
                ret_coef1 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0001, 0x0000, 0x00000240, 0 ); // AppleHDATDMBusManagerCS8409::disableTDMPath  coef read 2191

                new_coef1 = (ret_coef1 & 0xffbf); // clear our 0x40 bit
                myprintk_dbg("snd_hda_intel: masked cs42l83_headset_amp_disable_TDM_proper coef 0x01 update 0x%04x 0x%04x \n", ret_coef1, new_coef1);

                snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0001, new_coef1, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::disableTDMPath  coef write 2195
        }


        tdm_in_use(codec, 301);

        if (full)
        {
                snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0071, 0x0000, 0x00000000, 0 ); //   coef write 2452

                snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00000000);
        }
        else
        {

                snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x006c, 0x001f, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 2624

                ret_coef71 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0071, 0x0000, 0x0000800f, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef read 2628

                new_coef71 = (ret_coef71 & 0xffff); // why doesnt this really disable this here??
                myprintk_dbg("snd_hda_intel: masked cs42l83_headset_amp_disable_TDM_proper coef 0x71 update 0x%04x 0x%04x \n", ret_coef71, new_coef71);

                snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0071, 0x800f, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 2632

                snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  write verb 2635

        }

}

static void cs_8409_headset_amp_format_setup_disable(struct hda_codec *codec, int full)
{
        int retval;

        mycodec_info(codec, "cs_8409_headset_amp_format_setup_disable full %d\n", full);

        cs_8409_headset_amp_disable_TDM_proper(codec, full);

        // note this means the cached stream data in the hda_cvt_setup struct will now be inconsistent
        // we need to ensure any further stream format re-update MUST be a forced update
        // still not clear if should be calling eg __snd_hda_codec_cleanup_stream

        snd_hda_codec_write(codec, 0x0a, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x00a70600

        snd_hda_codec_write(codec, 0x0a, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000); // 0x00a20000

        retval = snd_hda_codec_read_check(codec, 0x2c, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000040, 0); // 0x02cf0700

        snd_hda_codec_write(codec, 0x2c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x02c70700

}


static void cs42l83_headset_mike_format_setup_enable(struct hda_codec *codec, int nullformat, int full)
{
        int retval = 0;
        int ret_coef71 = 0;
        int new_coef71 = 0;


        if (nullformat)
        {
                // note that 0x4031 is Apples fixed format - but this is for plugin stage when we have
                // not defined any format yet so just use it - we overwrite below when actually play
                snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_STREAM_FORMAT, 0x00004031); // 0x01a24031
                if (full)
                        snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000010); // 0x01a70610
        }
        else
        {
                if (full)
                        cs_8409_really_update_stream_format(codec, 0x1a, 1, 2, 0);
                else
                        cs_8409_really_update_stream_format(codec, 0x1a, 1, 0, 0);
        }

        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0012, 0xaccc, 0xffff, 0x0000cccc, 0, 0 ); // coef write mask 12272
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0011, 0x0001, 0xffff, 0x00000000, 0, 0 ); // coef write mask 12278

        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0049, 0x0000, 0x00008000, 0 ); //   coef read 12285
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0049, 0x0800, 0x00000000, 0 ); //   coef write 12289
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x004a, 0x0000, 0x00008000, 0 ); //   coef read 12293
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x004a, 0x0820, 0x00000000, 0 ); //   coef write 12297


        tdm_in_use(codec, 201);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x006c, 0x001f, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 12370

        ret_coef71 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0071, 0x0000, 0x0000800f, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef read 12374

        new_coef71 = (ret_coef71 & 0xffff);
        myprintk_dbg("snd_hda_intel: masked cs42l83_headset_mike_format_setup_enable coef 0x71 update 0x%04x 0x%04x \n", ret_coef71, new_coef71);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0071, 0x800f, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 12378

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  write verb 12381

        if (full)
        {

                retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 0); // 0x03cf0700

                snd_hda_codec_write(codec, 0x3c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000020); // 0x03c70720
        }

}

static void cs42l83_headset_mike_format_setup_disable(struct hda_codec *codec)
{
        int retval = 0;
        int ret_coef71 = 0;
        int new_coef71 = 0;

        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0049, 0x0000, 0x00000800, 0 ); //   coef read 13141
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0049, 0x8800, 0x00000000, 0 ); //   coef write 13145
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x004a, 0x0000, 0x00000820, 0 ); //   coef read 13149
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x004a, 0x8820, 0x00000000, 0 ); //   coef write 13153


        tdm_in_use(codec, 202);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x006c, 0x001f, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 13226

        ret_coef71 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0071, 0x0000, 0x0000800f, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef read 13230

        new_coef71 = (ret_coef71 & 0xffff);
        myprintk_dbg("snd_hda_intel: masked cs42l83_headset_mike_format_setup_disable coef 0x71 update 0x%04x 0x%04x \n", ret_coef71, new_coef71);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0071, new_coef71, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 13234

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  write verb 13237


        // note this means the cached stream data in the hda_cvt_setup struct will now be inconsistent
        // we need to ensure any further stream format re-update MUST be a forced update
        // still not clear if should be calling eg __snd_hda_codec_cleanup_stream

        snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x01a70600

        snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000); // 0x01a20000


        retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000020, 0); // 0x03cf0700

        snd_hda_codec_write(codec, 0x3c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03c70700

}

// NOTE - the following routines NOT fixed up yet - currently not used!!


// NOTE - end of unfixed routines


static void cs42l83_headset_amp_disable_and_mike_disable_TDM_proper(struct hda_codec *codec)
{
        int ret_coef1 = 0;
        int new_coef1 = 0;
        int ret_coef71 = 0;
        int new_coef71 = 0;

        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x0049, 0x0000, 0x00000800, 0 ); //   coef read 10459
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0049, 0x8800, 0x00000000, 0 ); //   coef write 10463
        snd_hda_coef_item(codec, 0, CS8409_VENDOR_NID, 0x004a, 0x0000, 0x00000820, 0 ); //   coef read 10467
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x004a, 0x8820, 0x00000000, 0 ); //   coef write 10471

        // this section is actually disabling the headset amp TDM setup

        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0082, 0x0000, 0xa800, 0x0000fc00, 0x5400, 0 ); // coef write mask 10475

        ret_coef1 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0001, 0x0000, 0x00000260, 0 ); // AppleHDATDMBusManagerCS8409::disableTDMPath  coef read 10481

        new_coef1 = (ret_coef1 & 0xffbf);
        myprintk_dbg("snd_hda_intel: masked cs42l83_headset_amp_disable_and_mike_disable_TDM_proper coef 0x01 update 0x%04x 0x%04x \n", ret_coef1, new_coef1);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0001, new_coef1, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::disableTDMPath  coef write 10485

        // end of section disabling the headset amp TDM setup


        tdm_in_use(codec, 401);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x006c, 0x001f, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 10494


        ret_coef71 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0071, 0x0000, 0x0000c00f, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef read 10498

        new_coef71 = (ret_coef71 & 0xffff); // I dont get this - it doesnt seem to change this at all - but this is for output 0x800f (headphones) or 0x400f (amps)
        myprintk_dbg("snd_hda_intel: masked cs42l83_headset_amp_disable_and_mike_disable_TDM_proper coef 0x71 update 0x%04x 0x%04x \n", ret_coef71, new_coef71);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0071, new_coef71, 0x00000000, 0 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  coef write 10502


        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, 0x7f0, 0x00b6 ); // AppleHDATDMBusManagerCS8409::configureTDMUR  write verb 10505

}

static void cs42l83_headset_amp_disable_and_mike_format_setup_disable(struct hda_codec *codec)
{
        int retval = 0;

        cs42l83_headset_amp_disable_and_mike_disable_TDM_proper(codec);

        // note this means the cached stream data in the hda_cvt_setup struct will now be inconsistent
        // we need to ensure any further stream format re-update MUST be a forced update
        // still not clear if should be calling eg __snd_hda_codec_cleanup_stream

        snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x01a70600

        snd_hda_codec_write(codec, 0x1a, 0, AC_VERB_SET_STREAM_FORMAT, 0x00000000); // 0x01a20000

        retval = snd_hda_codec_read_check(codec, 0x3c, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000020, 0); // 0x03cf0700
        snd_hda_codec_write(codec, 0x3c, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000000); // 0x03c70700

}


static void cs_8409_linein_format_setup_enable(struct hda_codec *codec)
{
        int ret_coef9 = 0;
        int new_coef9 = 0;

        struct cs8409_apple_spec *spec = codec->spec;

        // theres some weird issue here
        // index 0x0009 has bit 0x0080 set only after an unplug event with headset with mike
        // but then never seems to be turned off!!!

        // 0x45 -> 0x23 is line input


        // now updated to not write the Apple format but use my format setting routines
        // (remember we have limited the allowed formats to acceptable ones)
        // note that apparently we can set the format with the nid powered down but for setting the
        // stream id the nid has to be powered up
        // we may wish to ignore the power down here - because we reactivate the nid only a few steps
        // later


        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 10555); // 0x023f0500
        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000030, 10558); // 0x023f0500
        hda_set_node_power_state(codec, spec->linein_amp_nid, AC_PWRST_D0);


        // using the stored stream parameters update nid 0x23 stream parameters
        // we have limited the allowed formats so should only have working formats here
        cs_8409_really_update_stream_format(codec, spec->linein_amp_nid, 1, 1, 0);


        //retval = snd_hda_codec_read_check(codec, 0x23, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 10561); // 0x023f0500
        hda_set_node_power_state(codec, spec->linein_amp_nid, AC_PWRST_D3);


        ret_coef9 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0009, 0x0000, 0x000000b3, 0 ); // AppleHDAWidgetCS8409::setConnectionSelect  coef read 10563
        //new_coef9 = ret_coef9 | 0x80; // I dont get this bit set - see above
        new_coef9 = ret_coef9 | spec->reg9_linein_dmic_mo; // I dont get this bit set - see above
        myprintk_dbg("snd_hda_intel: masked cs_8409_linein_format_setup_enable coef 0x09 update 0x%04x 0x%04x \n", ret_coef9, new_coef9);
        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0009, new_coef9, 0x00000000, 0 ); // AppleHDAWidgetCS8409::setConnectionSelect  coef write 10567
        snd_hda_codec_write(codec, spec->linein_amp_nid, 0, AC_VERB_SET_CONNECT_SEL, 0x00000000); // 0x02370100

}

static void cs_8409_linein_stream_on_nid(struct hda_codec *codec)
{
        int retval;
        int reg_coef82 = 0;
        int new_coef82 = 0;

        struct cs8409_apple_spec *spec = codec->spec;

        reg_coef82 = snd_hda_coef_item_check(codec, 0, CS8409_VENDOR_NID, 0x0082, 0x0000, 0x00005401, 0 ); //   coef read 10584

        new_coef82 = (reg_coef82 | spec->reg82_linein_dmic_scl);
        myprintk_dbg("snd_hda_intel: masked cs_8409_linein_stream_on_nid coef 0x0082 update 0x%04x 0x%04x \n", reg_coef82, new_coef82);

        snd_hda_coef_item(codec, 1, CS8409_VENDOR_NID, 0x0082, new_coef82, 0x00000000, 10588 ); //   coef write 10588

        //retval = snd_hda_codec_read_check(codec, 0x45, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 0); // 0x045f0700
        retval = snd_hda_codec_read_check(codec, spec->linein_nid, 0, AC_VERB_GET_PIN_WIDGET_CONTROL, 0x00000000, 0x00000000, 0); // 0x045f0700

        snd_hda_codec_write(codec, spec->linein_nid, 0, AC_VERB_SET_PIN_WIDGET_CONTROL, 0x00000020); // 0x04570720


}

static void cs_8409_intmike_stream_conn_off_disable(struct hda_codec *codec)
{
        int retval;

        struct cs8409_apple_spec *spec = codec->spec;

        // more weird issue here
        // index 0x0009 has bit 0x0100 set only after an unplug event with headset with mike
        // it is reset

        // 0x44 -> 0x22 is internal (I think) mike input (macbook pro)

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001); // 0x04770301

        retval = snd_hda_codec_read_check(codec, spec->intmike_adc_nid, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000000, 0); // 0x022f0600
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000000, 0); // 0x022f0600

        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 10596); // 0x022f0500
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000030, 10599); // 0x022f0500
        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x02270600

        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 10602); // 0x022f0500
        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D3);

        // this is NOT from setConnectionSelect - unknown where from
        // very not clear what this does - it appears as part of the multiple disable/enables
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0009, 0x0100, 0x0000, 0x000000b3, 0x01b3, 0 ); // coef write mask 10604

}


static void cs_8409_intmike_stream_conn_off_enable(struct hda_codec *codec)
{
        int retval;

        struct cs8409_apple_spec *spec = codec->spec;

        snd_hda_codec_write(codec, CS8409_VENDOR_NID, 0, AC_VERB_SET_PROC_STATE, 0x00000001); // 0x04770301

        retval = snd_hda_codec_read_check(codec, spec->intmike_adc_nid, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000000, 0); // 0x022f0600
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_CONV, 0x00000000, 0x00000000, 0); // 0x022f0600

        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 10676); // 0x022f0500
        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000030, 10679); // 0x022f0500
        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D0);

        snd_hda_codec_write(codec, spec->intmike_adc_nid, 0, AC_VERB_SET_CHANNEL_STREAMID, 0x00000000); // 0x02270600

        //retval = snd_hda_codec_read_check(codec, 0x22, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000033, 10682); // 0x022f0500
        hda_set_node_power_state(codec, spec->intmike_adc_nid, AC_PWRST_D3);

        // this is NOT from setConnectionSelect - unknown where from
        // very not clear what this does - it appears as part of the multiple disable/enables
        snd_hda_coef_item_masked(codec, 2, CS8409_VENDOR_NID, 0x0009, 0x0000, 0x0100, 0x000001b3, 0x00b3, 0 ); // coef write mask 10684

}


static void cs_8409_intmike_linein_resetup(struct hda_codec *codec)
{
        struct cs8409_apple_spec *spec = codec->spec;

        // for some very strange reason we setup a 4 channel format after unplug of headset with mike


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


        cs_8409_really_update_stream_format(codec, spec->intmike_adc_nid, 1, 0, 0);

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


// this is where we need to decode the actions to be taken
// note that the button interrupts are undocumented for the cs42l42 (reserved)
// not yet clear which one is up and which one is down!!
// so after button detect 0x1b7b is 0x14 and 0x1b7c is 0x0a
// for 0x1b7b 0x14 are reserved bits for cs42l42 - but the 0x04 only seen on detection
// actual button presses are 0x01, 0x02 and button release 0x10
// for 0x1b7c 0x02 is a short release for buttons, 0x08 is reserved
// the mask bits for 0x1b7a seem to be 0xe7 for buttons defining 0x08 as the button detect interrupt
// (0x1b79 is mask, 0x1b7b status; 0x1b7a is mask, 0x1b7c is presumed status, 0x131b is mask, 0x1308 status
//  0x1320 is mask, 0x130f status)
#define TIP_SENSE_PLUG 0x400000
#define TIP_SENSE_UNPLUG 0x200000
#define BUTTON_DOWN_PRESS 0x10000
#define BUTTON_UP_PRESS 0x20000
#define BUTTON_RELEASE 0x100000
// pressing the play/pause button on earbuds yields 0x100 on down and 0x200 on up
#define BUTTON_TOGGLE_DOWN_PRESS 0x100
#define BUTTON_TOGGLE_UP_PRESS 0x200
#define BUTTON_DETECT_MAIN 0x1800  // we only see 0x800 but the mask allows for these 2 bits
#define BUTTON_DETECT_MASK 0x60
#define BUTTON_DETECT1 0x40
#define BUTTON_DETECT2 0x20
#define MIKE_CONNECT 0x02
#define BUTTONS (BUTTON_UP_PRESS | BUTTON_DOWN_PRESS | BUTTON_TOGGLE_UP_PRESS | BUTTON_TOGGLE_DOWN_PRESS)
#define HSDET_AUTO_DONE 0x02
#define PDN_DONE 0x01

static void cs_8409_headset_plugin_event(struct hda_codec *codec);
static void cs_8409_headset_unplug_event(struct hda_codec *codec);
static void cs_8409_headset_type_detect_event(struct hda_codec *codec);
static int cs_8409_set_power_state(struct hda_codec *codec, int power_state);
static void cs_8409_enable_headset_streaming(struct hda_codec *codec);
static void cs_8409_headset_button_detect_event(struct hda_codec *codec);
static void cs_8409_headset_button_event(struct hda_codec *codec, int buttons);
static void cs_8409_plugin_event_continued(struct hda_codec *codec);


static void cs_8409_interrupt_action(struct hda_codec *codec, int int_response)
{
        int update_jacks = 0;
        struct cs8409_apple_spec *spec = codec->spec;

        // so if Im analyzing the Dell code correctly
        // I think we should only do the snd_hda_jack_report_sync after all jack detection
        // plus all nid mute/unmute and widget output/input enable
        // because the Dell code first does tip sense, then (if wanted) jack type detection
        // then runs snd_hda_jack_unsol_event which does any callbacks
        // and finally the snd_hda_jack_report_sync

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
                // so although this more consistent with linux way (all automute etc callbacks done before report sync)
                // it seems we need to update the linux user side before doing the amp reset when playing
                // with cs_8409_cs42l83_jack_report_sync here there is a few 10s milliseconds period where get anomalous volume
                // because we start playing through the amps while linux user side still says its headphone output
                // - this may be because updating the linux user side takes a little while
        }
        else if ((int_response & HSDET_AUTO_DONE) == HSDET_AUTO_DONE)
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - headset detected\n");

                cs_8409_headset_type_detect_event(codec);

                // and this is where life gets really complicated
                // if we have a mike we do a button detect - but that leads to an unsolicited response
                // so we only continue here I think if we dont have a mike
                if (!(spec->have_mike)) {
                        cs_8409_cs42l83_mark_jack(codec);
                        cs_8409_plugin_event_continued(codec);
                        dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - headset detect no mike jack_report_sync\n");
                        cs_8409_cs42l83_jack_report_sync(codec);
                }
        }
        // not clear what test is here - but this should check what we see - one button interrupt seems to be activated
        // when doing the button detect
        // not sure what the exact button interrupt is - we get 0x140800
        // so the button detect interrupt is 0x0800 - the 0x140000 are actual button interrupts (undocumented for cs42l42)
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
        struct cs8409_apple_spec *spec = codec->spec;
        int headset_plugged_in = 0;
        int retval = 0;

        mycodec_info(codec, "cs_8409_plugin_event_continued start\n");

        // 0 is power state - 0 is powered on +ve powered/powering down
        // headset_plugged_in indicates if headset still plugged in or not
        headset_plugged_in = cs_8409_set_power_state(codec, 0);

        mycodec_info(codec, "cs_8409_plugin_event_continued headset_plugged_in %d\n", headset_plugged_in);

        if (headset_plugged_in)
        {
                // now handle plugin while playing
                if (spec->playing)
                {

                        cs_8409_amps_disable_streaming(codec);


                        cs_8409_enable_headset_streaming(codec);


                        // the following is just cs_8409_enable_headset_streaming
                        //cs43l83_headset_amp_format_setup(codec);
                        // power on audio output


                        // so OSX now does another one of its enable off/enable on - ignoring

                        //headphone_play_stop_buffers_off(codec);
                        //headphone_play_stop_power_off(codec);
                        //headphone_play_stop_headphone_format_setup_disable(codec);


                        // we need to reset formats here - so we follow the same path as a simple amp
                        // or headphone play ie after the pre-prepare we force a reset of the
                        // of the stream format

                        // using explicit nid here!!

                }
                else
                {

                        // try removing this - we still do a partial setup when actually play on OSX
                        // and if we stop play then do another play we do a full setup
                        // - why not just enable when we play??
                        // in any case we initially made this a full setup and it worked

                        // so now think on OSX we pre-setup the headphone and mike here
                        // when we dont know if we will be playing or capturing
                        // in particular realised that cs42l83_configure_serial_port is only called
                        // for the headphone setup - but it sets both primary ASP (Audio Serial Port)
                        // transmit and receive frequencies - which would seem to be important for
                        // capturing!!


                }

                // NOTA BENE - no concept/implementation of plugging in while capturing!!

                mycodec_info(codec, "cs_8409_plugin_event_continued headset_phase %d\n", spec->headset_phase);

                // this event now gets called if boot with headset plugged in
                // but from this point the boot phase setup is different
                // -  now a headset_phase of 1 indicates booted with headset plugged in
                // - headset phase of 2 or more means post boot headset plugin
                if (spec->headset_phase >= 2)
                {

                        // ensure the intmike/linein nids are powered off
                        cs_8409_inputs_power_nids_off(codec);


                        retval = cs42l83_headphone_sense(codec);

                        mycodec_info(codec, "cs_8409_plugin_event_continued headphone sense 0x%x\n", retval);

                        if (!(retval & 0x80))
                        {
                                dev_dbg(hda_codec_dev(codec), "cs_8409_plugin_event_continued JACK DISCONNECT UNIMPLEMENTED!!\n");
                        }

                        if (spec->have_mike)
                        {
                                if (spec->capturing && !spec->capturing_headset)
                                {
                                        codec_dbg(codec, "cs_8409_plugin_event_continued: switching active capture to headset mic\n");
                                        snd_hda_codec_cleanup_stream(codec, spec->intmike_adc_nid);
                                        cs_8409_capturestop_real(codec);
                                }

                                cs_8409_intmike_linein_disable(codec);

                                switch_input_src(codec);

                                cs_8409_headset_mike_buttons_enable(codec);

                                if (spec->capturing && !spec->capturing_headset &&
                                    spec->gen.cur_adc_stream_tag)
                                {
                                        cs_8409_store_stream_format(codec, 0x1a,
                                                                    spec->gen.cur_adc_stream_tag,
                                                                    spec->gen.cur_adc_format);
                                        if (spec->headset_play_format_setup_needed)
                                        {
                                                cs_8409_headplay_real(codec);
                                                spec->headset_play_format_setup_needed = 0;
                                        }
                                        if (spec->headset_capture_format_setup_needed)
                                        {
                                                cs_8409_headcapture_real(codec);
                                                spec->headset_capture_format_setup_needed = 0;
                                        }
                                        snd_hda_codec_setup_stream(codec, 0x1a,
                                                                   spec->gen.cur_adc_stream_tag, 0,
                                                                   spec->gen.cur_adc_format);
                                        spec->gen.cur_adc = 0x1a;
                                        spec->capturing_headset = 1;
                                }

                        }
                }

        }
        else
               {} // headset unplugged - should be handled by the unplug interrupt

        mycodec_info(codec, "cs_8409_plugin_event_continued end\n");
}

static void cs_8409_plugin_handle_detect(struct hda_codec *codec);
static void cs_8409_plugin_complete_detect(struct hda_codec *codec, int unplug);


static void cs_8409_headset_plugin_event(struct hda_codec *codec)
{
        int retval;
        struct cs8409_apple_spec *spec = codec->spec;

        mycodec_info(codec, "cs_8409_headset_plugin_event pre  plugin handle_detect\n");

        cs_8409_plugin_handle_detect(codec);

        mycodec_info(codec, "cs_8409_headset_plugin_event post plugin handle_detect\n");


        //retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000000, 1066); // 0x001f0500

        // this seems to be here but no idea where coming from
        retval = read_gpio_status_check(codec);


        // following code likely from AppleHDAMikeyInternalCS8409::handleJackDetectUR
        // moved from cs_8409_plugin_handle_detect

        // then call setTimer to initiate function after a time period

        // this is NOT a debug sleep - it occurs on all plugin events on OSX for some reason
        msleep(1800);

        //retval = snd_hda_codec_read_check(codec, codec->core.afg, 0, AC_VERB_GET_POWER_STATE, 0x00000000, 0x00000000, 1069); // 0x001f0500


        mycodec_info(codec, "cs_8409_headset_plugin_event pre  plugin complete_detect\n");

        cs_8409_plugin_complete_detect(codec, 1);

        mycodec_info(codec, "cs_8409_headset_plugin_event post plugin complete_detect\n");

        spec->headset_phase = 3;

}

static void cs_8409_plugin_handle_detect(struct hda_codec *codec)
{
        struct cs8409_apple_spec *spec = codec->spec;

        // now think this is AppleHDAMikeyInternalCS8409::handleJackDetectUR

        // which calls:
        // AppleHDAMikeyInternalCS8409::disableButtonDetection
        // AppleHDAMikeyInternalCS8409::enableHPClamps

        // AppleHDAMikeyInternalCS8409::enableHPClamps calls:
        // AppleHDATDM_Codec::setHPOutClamp

        mycodec_info(codec, "cs_8409_plugin_handle_detect start\n");

        // this is a pre-value - indicates we have had a jack detect
        // but set to 1 when have checked with cs42l83_headphone_sense for headset
        // at the moment not used
        spec->jack_present = 2;

        cs42l83_headset_button_detect_interrupts_off(codec);

        cs42l83_headset_set_hpout_clamp_disable(codec);

        msleep(1);

        mycodec_info(codec, "cs_8409_plugin_handle_detect end\n");
}

static void cs_8409_plugin_complete_detect(struct hda_codec *codec, int unplug)
{
        int retval;
        struct cs8409_apple_spec *spec = codec->spec;

        // so AppleHDAMikeyInternalCS8409::generalTimerCallback calls AppleHDAMikeyInternalCS8409::completeJackDetectUR
        // AppleHDAMikeyInternalCS8409::generalTimerCallback is set as a timer callback in the AppleHDAMikeyInternal::init
        // using the IOTimerEventSource::timerEventSource function

        // this is AppleHDAMikeyInternalCS8409::completeJackDetectUR
        // its first call is to AppleHDATDM_Codec::getHeadphonePinSense
        // which if returns 0 in the bool arg jumps to AppleHDAMikeyInternalCS8409::handleJackDisconnectUR
        // - which does the disconnect

        mycodec_info(codec, "cs_8409_plugin_complete_detect start\n");

        // so thats weird - the first call is a power call which doesnt seem to exist in the log

        retval = cs42l83_headphone_sense(codec);

        mycodec_info(codec, "cs_8409_plugin_complete_detect headphone sense 0x%x\n", retval);

        if ((retval & 0x80))
        {
                mycodec_info(codec, "cs_8409_plugin_complete_detect headphone sensed\n");

                spec->jack_present = 1;
                spec->headset_enable = 1;

                cs42l83_complete_jack_detect(codec);

                cs42l83_power_hs_bias_on(codec);

                // this seems to be setting an interrupt on 0x131b for headset detect
                // - but there doesnt seem to be a delay anywhere here
                // so it must be immediately triggered

                cs42l83_enable_hs_auto_int_on(codec);


                if (unplug)
                        cs42l83_unplug_interrupt_setup(codec);


                cs42l83_set_hpout_pulldown_off(codec);

                cs42l83_headset_detect_on(codec);

        }
        else
        {
                mycodec_info(codec, "cs_8409_plugin_complete_detect headphone NOT sensed\n");

                spec->jack_present = 0;
                spec->headset_enable = 0;

                // AppleHDAMikeyInternalCS8409::handleJackDisconnectUR

                dev_dbg(hda_codec_dev(codec), "cs_8409_plugin_complete_detect no headphone UNIMPLEMENTED!!\n");

        }

        mycodec_info(codec, "cs_8409_plugin_complete_detect end\n");
}


static void cs_8409_headset_type_detect_event(struct hda_codec *codec)
{
        int flag = 1;
        int headset_type = 0;
        struct cs8409_apple_spec *spec = codec->spec;

        // this is AppleHDAMikeyInternalCS8409::handleTypeDetectUR
        // dont yet see the path to call this - Im guessing from some messaging call

        mycodec_info(codec, "cs_8409_headset_type_detect_event start\n");

        // I think we get to here if have either an unplug event or headset detect event
        // - in both cases we need to turn off the headset detect interrupt
        // and unset for headset detect

        //plugin_enable_hs_auto_int_off(codec);
        cs42l83_enable_hs_auto_int_off(codec);

        //headset_type = plugin_headset_type(codec);
        headset_type = cs42l83_headset_type(codec);

        // we then have options based on the headset type
        headset_type = headset_type & 0x3;

        // types are 0x00 (1), 0x01 (2), 0x02 (3) and 0x3 (4)
        // type 1 Pin 1 Left, Pin 2 Right, Pin 3 Gnd, Pin 4 Mic
        // type 2 Pin 1 Left, Pin 2 Right, Pin 3 Mic, Pin 4 Gnd
        // type 3 Pin 1 Left, Pin 2 Right, Pin 3 Gnd, Pin 4 Gnd
        // type 4 Optical!!

        mycodec_info(codec, "cs_8409_headset_type_detect_event headset type %d\n", headset_type);

        if (headset_type == 0x00 && flag == 0)
        {
                // 0x74df1

                // if ?? goto 0x74ee2

                // if ?? goto 0x751e8

                        // 0x74e42

                        //plugin_headset_detect_off(codec);


                        // possible AppleHDAMikeyInternalCS8409::handleJackDetectUR

                        // goto 0x7546d
                        // IOLog()
                        // goto 0x75198
                        // return


                        // 0x751e8


                        // if dont sense headphone guess we do AppleHDAMikeyInternalCS8409::handleJackDisconnectUR

                        //        // AppleHDAMikeyInternalCS8409::handleJackDisconnectUR
                        //        goto 0x74ee2

                        // error!!
        }

        if (headset_type == 0x00)
        {
                // 0x74df1
                // goto 0x74ee2
                spec->headset_type = 1;
                spec->have_mike = 1;
                dev_dbg(hda_codec_dev(codec), "cs_8409_headset_type_detect_event headset has mike!!\n");
        }
        else if (headset_type == 0x01)
        {
                // 0x74e98
                // insert Mikey event 0xfe
                // goto 0x74ee2
                spec->headset_type = 2;
                spec->have_mike = 1;
                dev_dbg(hda_codec_dev(codec), "cs_8409_headset_type_detect_event headset has mike!!\n");
                }
        else if (headset_type == 0x02)
        {
                // 0x74eb9
                // goto 0x74ee2
                spec->headset_type = 3;
                dev_dbg(hda_codec_dev(codec), "cs_8409_headset_type_detect_event headset does not have mike!!\n");
        }
        else if (headset_type == 0x03)
        {
                // this is SPDIF!!
                // 0x74ec3
                // insert Mikey event 0xfc
                spec->headset_type = 4;
                dev_dbg(hda_codec_dev(codec), "cs_8409_headset_type_detect_event headset does not have mike!!\n");
        }

        // 0x74ee2

        cs42l83_headset_detect_off(codec);

        cs42l83_set_hpout_pulldown_on(codec);

        msleep(1);

        // 0x74ff1

        cs42l83_set_hpout_clamp_enable(codec);

        msleep(1);


        if (spec->have_mike)
        {

                cs42l83_enable_hsbias_auto_clamp_on(codec);

                cs42l83_enable_hsbias_auto_clamp_off0(codec);

                // I dont see a difference in these 2 functions
                cs42l83_power_hs_bias_off(codec);

                // difference from no mike headphones

                cs42l83_setup_button_detect(codec);

                cs42l83_power_hs_bias_button_on(codec);

                cs42l83_enable_hsbias_auto_clamp_off1(codec);

        }
        else
        {
                // goto 0x75a02

                // 0x750a2

                cs42l83_headset_mike_detect_off(codec);

                cs42l83_power_hs_bias_off(codec);
        }


        // 0x75149

        // there is a call to dispatchStatelessTagToEngines which is likely what initiates the stream setup etc


        // 0x7546d

        // 0x75198

        // there is an unknown call here - possible setPowerState
        // cannot figure out if this is doing anything - none of the functions seem to fit the log
        // so now think this function isnt really doing anything
        // and the setPowerState is from some other function call path ie the result
        // of dispatchStatelessTagToEngines


        // exit routine after this

        mycodec_info(codec, "cs_8409_headset_type_detect_event end\n");
}


static int cs_8409_set_power_state(struct hda_codec *codec, int power_state)
{
        int retval = 0;
        int retstate = 0;
        int flag = 0;

        mycodec_info(codec, "cs_8409_set_power_state start\n");

        // this is likely AppleHDAMikeyInternalCS8409::setPowerState as there is
        // a pin sense and handleJackDisconnectUR in AppleHDAMikeyInternalCS8409::setPowerState
        // in fact all AppleHDAMikeyInternalCS8409::setPowerState does is check the headphone sense
        // and then either do a handleJackDisconnectUR or handleJackDetectUR

        if (flag)
        {
                // check for headphone whatever power state of HDA is

                retval = cs42l83_headphone_sense(codec);

                // if sense headphone guess we do AppleHDAMikeyInternalCS8409::handleJackDetectUR

                if ((retval & 0x80))
                {
                        // AppleHDAMikeyInternalCS8409::handleJackDetectUR
                        dev_dbg(hda_codec_dev(codec), "cs_8409_set_power_state JACK DETECT UNIMPLEMENTED!!\n");
                }

                retstate = 0;
        }
        else
        {
                // only check for headphone if HDA powered up
                if (power_state == 0)
                {
                        retval = cs42l83_headphone_sense(codec);

                        // if dont sense headphone guess we do AppleHDAMikeyInternalCS8409::handleJackDisconnectUR

                        if (!(retval & 0x80))
                        {
                                // AppleHDAMikeyInternalCS8409::handleJackDisconnectUR
                                dev_dbg(hda_codec_dev(codec), "cs_8409_set_power_state JACK DISCONNECT UNIMPLEMENTED!!\n");
                                retstate = 0;
                        }
                        else
                                retstate = 1;
                }
        }

        mycodec_info(codec, "cs_8409_set_power_state end\n");

        return retstate;
}


static void cs_8409_headset_button_detect_event(struct hda_codec *codec)
{
        int ret_button;
        int ret_mike;
        struct cs8409_apple_spec *spec = codec->spec;

        mycodec_info(codec, "cs_8409_headset_button_detect_event start\n");

        // this returns significant state - headphone sense (shift 16), and 2 reads from register 0x1b78 (second one shifted 8)
        ret_button = cs42l83_handle_button_detect(codec);

        mycodec_info(codec, "cs_8409_headset_button_detect_event button data 0x%08x\n", ret_button);

        // so now seen on imacs we have a button detect of 0x20 rather than 0x40 previously seen
        // - this maybe an Apple headset/non-Apple headset issue rather than imac issue (the headset was non-Apple)
        if (ret_button & BUTTON_DETECT_MASK)
        {
                mycodec_info(codec, "cs_8409_headset_button_detect_event HAVE BUTTON\n");
                spec->have_buttons = 1;
        }

        // this is a read from same register 0x1b78 - which seems to contain both senses
        // - button sense 0x40/0x20 (assumed) and mike sense 0x02 - known but undocumented
        // do we do anything with this??
        // we have aleady set have_mike prior to this
        // could log an error here
        ret_mike = cs42l83_mike_connected(codec);

        mycodec_info(codec, "cs_8409_headset_button_detect_event mike data 0x%08x\n", ret_mike);

        if ((ret_mike & MIKE_CONNECT) != MIKE_CONNECT)
                dev_err(hda_codec_dev(codec), "ERROR - has mike but mike not connected - not analyzed!!\n");


        mycodec_info(codec, "cs_8409_headset_button_detect_event end\n");
}

static void cs_8409_headset_button_event(struct hda_codec *codec, int buttons)
{
        int btn_state = 0;

        mycodec_info(codec, "cs_8409_headset_button_event  buttons 0x%08x\n", buttons);

        if (buttons & BUTTON_TOGGLE_DOWN_PRESS)
                btn_state |= SND_JACK_BTN_0;
        if (buttons & BUTTON_UP_PRESS)
                btn_state |= SND_JACK_BTN_1;
        if (buttons & BUTTON_DOWN_PRESS)
                btn_state |= SND_JACK_BTN_2;

        snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, btn_state);
        snd_hda_jack_report_sync(codec);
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

        // part of AppleHDAMikeyInternalCS8409::handleButtonDetectUR

        cs42l83_configure_headset_button_interrupts(codec);

        cs42l83_enable_hsbias_auto_clamp_off2(codec);

        // following coded explicitly in handleButtonDetectUR

        cs42l83_hsbias_sense_on(codec);

}


static void cs_8409_unplug_handle_disconnect(struct hda_codec *codec);

static void cs_8409_headset_unplug_event(struct hda_codec *codec)
{
        int retval;

        mycodec_info(codec, "cs_8409_headset_unplug_event start\n");

        // Im guessing we are ensuring headphone is unplugged here
        // what to do if not!!
        retval = cs42l83_headphone_sense(codec);

        if ((retval & 0x80))
        {
                dev_dbg(hda_codec_dev(codec), "cs_8409_headset_unplug_event headphone still sensed - NOT HANDLED - UNIMPLEMENTED!!!\n");
        }
        else
        {
                mycodec_info(codec, "cs_8409_headset_unplug_event headphone not sensed - OK\n");

                cs_8409_unplug_handle_disconnect(codec);
        }

        mycodec_info(codec, "cs_8409_headset_unplug_event end\n");
}

static void cs_8409_unplug_handle_disconnect(struct hda_codec *codec)
{
        int retval;
        struct cs8409_apple_spec *spec = codec->spec;

        mycodec_info(codec, "cs_8409_unplug_handle_disconnect start\n");


        cs42l83_plugin_interrupt_setup(codec);

        cs42l83_enable_hs_auto_int_off(codec);

        cs42l83_headset_detect2_off(codec);


        if (spec->have_mike)
        {
                cs42l83_power_hs_bias_off(codec);

                cs42l83_enable_hsbias_auto_clamp_off3(codec);

                cs42l83_disable_button_interrupts(codec);
        }


        // Im guessing we are ensuring headphone is unplugged here
        // what to do if not!!
        retval = cs42l83_headphone_sense(codec);

        if ((retval & 0x80))
        {
                dev_err(hda_codec_dev(codec), "cs_8409_unplug_handle_disconnect headphone still sensed - NOT HANDLED - UNIMPLEMENTED!!!\n");
        }
        else
        {
                mycodec_info(codec, "cs_8409_unplug_handle_disconnect headphone not sensed - OK\n");

                // even here this still has audio glitch
                // - but with 100 ms wait later seems to fix it

                // silly me - we must update this here so jack_detect_update in jack_report_sync will determine the headset has been unplugged
                spec->jack_present = 0;
                spec->have_buttons = 0;
                snd_hda_jack_set_button_state(codec, CS8409_CS42L83_HP_PIN_NID, 0);

                // try setting ALL jacks dirty - likely not needed

                dev_dbg(hda_codec_dev(codec), "cs_8409_interrupt_action - unplug jack_report_sync\n");
                cs_8409_cs42l83_jack_report_sync(codec);


                if (spec->playing)
                {
                        mycodec_info(codec, "cs_8409_unplug_handle_disconnect playing 1 start\n");

                        cs42l83_headset_enable_off(codec);

                        cs42l83_power_off_codec_output(codec);

                        cs42l83_buffers_onoff(codec, 0);

                        if ((spec->have_mike))
                                cs_8409_headset_amp_format_setup_disable(codec, 0);
                        else
                        {
                                cs42l83_power_onoff(codec, 0);

                                cs_8409_headset_amp_format_setup_disable(codec, 1);
                        }


                        cs42l83_headset_enable_off(codec);

                        cs42l83_power_off_codec_output(codec);

                        mycodec_info(codec, "cs_8409_unplug_handle_disconnect playing 1 end\n");
                }

                // so we have determined the volume/glitch issues are after this

                // with previous jack_report_sync and this wait dont have a glitch
                msleep(100);

                // silly me - we must update this here so jack_detect_update in jack_report_sync will determine the headset has been unplugged


                // add a wait for user side update - still get a small glitch


                // this is done if playing or not??
                // - changing - only setup amps if still playing

                if (spec->playing)
                {
                        mycodec_info(codec, "cs_8409_unplug_handle_disconnect playing 2 start\n");


                        play_setup_TDM_amps12(codec, 1);


                        play_setup_amps12(codec);


                        play_setup_TDM_amps34(codec);


                        play_setup_amps34(codec);


                        play_sync_converters_on(codec);


                        // so here linux user side reports still headphone output (because originally had not yet done
                        // jack_report_sync) which leads to audio glitch with output now through speakers
                        // so we need to update linux user side after headphone output disable above
                        // (the volume mismatch previously heard was due to incorrect handling of nid 0x03 update for stereo (ie 2 channel) source)
                        // can only think its delay from jack_report_sync till linux user side updated
                        // (we dont really have a massive lot of commands from here till jack_report_sync
                        // (here would be more consistent with linux way which does all power/automute/automic etc callbacks before jack_report_sync)


                        // silly me - we must update this here so jack_detect_update in jack_report_sync will determine the headset has been unplugged


                        mycodec_info(codec, "cs_8409_unplug_handle_disconnect playing 2 end\n");
                }

                // more duplicated disable/enables


                if (!(spec->have_mike))
                {
                        cs_8409_inputs_power_nids_off(codec);
                }

                // and another headphone sense

                retval = cs42l83_headphone_sense(codec);

                if ((retval & 0x80))
                {
                        dev_err(hda_codec_dev(codec), "cs_8409_unplug_handle_disconnect headphone sensed again - NOT HANDLED - UNIMPLEMENTED!!!\n");
                }
                else
                {
                        mycodec_info(codec, "cs_8409_unplug_handle_disconnect headset not sensed - OK\n");


                        if (spec->have_mike)
                        {
                                mycodec_info(codec, "cs_8409_unplug_handle_disconnect headset have mike start\n");

                                if (spec->capturing && spec->capturing_headset)
                                        snd_hda_codec_cleanup_stream(codec, 0x1a);

                                cs42l83_mike_disable(codec);

                                cs42l83_power_onoff(codec, 0);

                                cs42l83_headset_amp_disable_and_mike_format_setup_disable(codec);

                                switch_input_src(codec);

                                cs_8409_intmike_linein_resetup(codec);

                                if (spec->capturing && spec->capturing_headset &&
                                    spec->gen.cur_adc_stream_tag)
                                {
                                        codec_dbg(codec, "cs_8409_unplug_handle_disconnect: switching active capture back to internal mic\n");
                                        cs_8409_store_stream_format(codec, spec->intmike_adc_nid,
                                                                    spec->gen.cur_adc_stream_tag,
                                                                    spec->gen.cur_adc_format);
                                        cs_8409_capture_real(codec);
                                        snd_hda_codec_setup_stream(codec, spec->intmike_adc_nid,
                                                                   spec->gen.cur_adc_stream_tag, 0,
                                                                   spec->gen.cur_adc_format);
                                        spec->gen.cur_adc = spec->intmike_adc_nid;
                                        spec->capturing_headset = 0;
                                }

                                mycodec_info(codec, "cs_8409_unplug_handle_disconnect headset have mike end\n");
                        }

                        if (spec->playing)
                        {
                                if (!(spec->have_mike))
                                {
                                        cs_8409_inputs_power_nids_off(codec);
                                }
                        }

                        if (spec->have_mike)
                                cs_8409_inputs_power_nids_off(codec);


                        mycodec_info(codec, "cs_8409_unplug_handle_disconnect headset disable start\n");

                        cs42l83_unplug_headset_detect_off(codec);

                        mycodec_info(codec, "cs_8409_unplug_handle_disconnect headset disable 1\n");

                        cs42l83_headset_switch_control(codec);

                        mycodec_info(codec, "cs_8409_unplug_handle_disconnect headset disable end\n");
                }

        }

        mycodec_info(codec, "cs_8409_unplug_handle_disconnect headset about to reset vars\n");

        // and reset all headset variables

        spec->jack_present = 0;

        spec->headset_type = 0;

        spec->have_mike = 0;

        spec->have_buttons = 0;

        spec->headset_play_format_setup_needed = 1;
        spec->headset_capture_format_setup_needed = 1;

        spec->headset_presetup_done = 0;

        mycodec_info(codec, "cs_8409_unplug_handle_disconnect jack_present %d\n", spec->jack_present);

        mycodec_info(codec, "cs_8409_unplug_handle_disconnect end\n");
}

static void cs42l83_headset_play_setup_on(struct hda_codec *codec)
{

        // this is the function AppleHDATDM_CS42L83::enable for turning on headset for play


        // the following section is often done pre-play

        cs42l83_configure_int_mclk(codec);

        cs42l83_power_onoff(codec, 1);

        cs42l83_configure_serial_port(codec);


        // the following section always done before play

        cs42l83_output_set_input_sample_rate(codec);

        cs42l83_setup_audio_output(codec);

               // headset_setup_SPDIF_output(codec); - presumably if is SPDIF setup

        cs42l83_buffers_onoff(codec, 1);

}


static void cs42l83_headset_disable(struct hda_codec *codec)
{
        myprintk("snd_hda_intel: cs42l83_headset_disable start\n");

        myprintk("snd_hda_intel: cs42l83_buffers_onoff start\n");

        cs42l83_buffers_onoff(codec, 0);

        myprintk("snd_hda_intel: cs42l83_buffers_onoff end\n");
        myprintk("snd_hda_intel: cs42l83_power_onoff start\n");

        cs42l83_power_onoff(codec, 0);

        myprintk("snd_hda_intel: cs42l83_power_onoff end\n");

        myprintk("snd_hda_intel: cs42l83_headset_disable end\n");
}


static void cs_8409_enable_headset_streaming(struct hda_codec *codec)
{

        mycodec_info(codec, "cs_8409_enable_headset_streaming start\n");

        // debug status check - 0x27 here
        read_gpio_status_check(codec);

        // dont really have any idea how to get to here
        // Im guessing from messaging

        cs43l83_headset_amp_format_setup(codec, 1, 1);

        cs42l83_headset_play_setup_on(codec);

        // power on audio output
        cs42l83_set_power_state_on(codec, 0);

        cs42l83_headset_enable_on(codec);

        mycodec_info(codec, "cs_8409_enable_headset_streaming end\n");

}

static void cs_8409_disable_headset_streaming(struct hda_codec *codec)
{

        mycodec_info(codec, "snd_hda_intel: cs_8409_disable_headset_streaming start\n");

        // why do we do the headphone disable/poweroff codec output twice??
        // but we do - repeatedly seen in logs

        // this was cs42l83_headset_disable(codec, 1);

        cs42l83_headset_enable_off(codec);

        myprintk("snd_hda_intel: cs_8409_disable_headset_streaming cs42l83_power_off_codec_output start\n");

        cs42l83_power_off_codec_output(codec);

        myprintk("snd_hda_intel: cs_8409_disable_headset_streaming cs42l83_power_off_codec_output end\n");

        cs42l83_headset_disable(codec);


        cs_8409_headset_amp_format_setup_disable(codec, 1);


        // this was cs42l83_headset_disable(codec, 0);

        cs42l83_headset_enable_off(codec);

        myprintk("snd_hda_intel: cs_8409_disable_headset_streaming 1 cs42l83_power_off_codec_output start\n");

        cs42l83_power_off_codec_output(codec);

        myprintk("snd_hda_intel: cs_8409_disable_headset_streaming 1 cs42l83_power_off_codec_output end\n");


        mycodec_info(codec, "snd_hda_intel: cs_8409_disable_headset_streaming end\n");
}


static void cs_8409_headplay_real(struct hda_codec *codec)
{
        struct cs8409_apple_spec *spec = codec->spec;

        mycodec_info(codec, "cs_8409_headplay_real start\n");

        if (spec->headset_enable == 0)
        {
                mycodec_info(codec, "cs_8409_headplay_real enable 0\n");
        }
        else if (spec->headset_enable == 1)
        {
                mycodec_info(codec, "cs_8409_headplay_real enable 1\n");
                cs_8409_enable_headset_streaming(codec);
        }
        else if (spec->headset_enable == 2)
        {
                mycodec_info(codec, "cs_8409_headplay_real enable 2\n");
        }

        mycodec_info(codec, "cs_8409_headplay_real end\n");
}


static void cs_8409_headplaystop_real(struct hda_codec *codec)
{

        mycodec_info(codec, "cs_8409_headplaystop_real start\n");

        cs_8409_disable_headset_streaming(codec);

        mycodec_info(codec, "cs_8409_headplaystop_real end\n");
}

static void cs_8409_enable_headset_mike_streaming(struct hda_codec *codec)
{

        mycodec_info(codec, "cs_8409_enable_headset_mike_streaming start\n");

        // debug status check - 0x27 here
        read_gpio_status_check(codec);

        // dont really have any idea how to get to here
        // Im guessing from messaging


        // NOTE - there are big ordering issues here
        //        - here we setup the headphone output before the mike
        //        - this maybe because Quicktime defaults to enabling play when recording
        //        unfortunately looks as tho linux tends to open the capture stream before the playback stream
        //        - so going to ignore this here

        // this sets up the headphones
        // note this only does a partial headset amp setup compared to a base headset play
        // power on audio output


        ////cs43l83_headset_amp_format_setup_partial
        //cs43l83_headset_amp_format_setup(codec, 0);


        cs42l83_headset_mike_format_setup_enable(codec, 0, 1);

        cs42l83_input_set_output_sample_rate(codec);

        cs42l83_mike_setup_audio_input(codec);

        cs42l83_mike_enable(codec);


        // power on the codec/audio input
        cs42l83_set_power_state_on(codec, 1);

        // unmute audio input
        cs42l83_headset_mike_adc_unmutevol(codec, 1);


        // for partial setup only


        // this is all done in the capture hook after this call
        //read_gpio_status
        //read_gpio_status
        //cs42l83_read_status_and_clear_interrupt
        //read_gpio_status
        //cs42l83_disambiguate_ur_from_int
        //read_gpio_status
        //read_gpio_status
        //read_gpio_status
        //cs42l83_read_status_and_clear_interrupt
        //read_gpio_status
        //cs42l83_disambiguate_ur_from_int
        //read_gpio_status

        mycodec_info(codec, "cs_8409_enable_headset_mike_streaming end\n");
}

static void cs_8409_disable_headset_mike_streaming(struct hda_codec *codec)
{

        mycodec_info(codec, "snd_hda_intel: cs_8409_disable_headset_mike_streaming start\n");


        // NOTE - there are big ordering issues here
        //        although here the mike is turned off before the headphone output

        // mute ADC
        cs42l83_headset_mike_adc_unmutevol(codec, 0);

        cs42l83_power_off_codec_input(codec);

        cs42l83_mike_disable(codec);

        cs42l83_headset_mike_format_setup_disable(codec);

        // and duplicate the above!!
        cs42l83_headset_mike_adc_unmutevol(codec, 0);
        cs42l83_power_off_codec_input(codec);


        // the following is disabling the headphone component
        // - assuming this is done by the playback hooks

        //cs42l83_headset_enable_off
        //cs42l83_power_off_codec_output
        //cs42l83_buffers_onoff
        //cs42l83_headset_power_off
        //cs_8409_headset_amp_format_setup_disable
        //cs42l83_headset_enable_off
        //cs42l83_power_off_codec_output

        //cs_8409_external_device_unsolicited_response
        //cs_8409_read_status_and_clear_interrupt
        //read_gpio_status
        //read_gpio_status
        //cs42l83_read_status_and_clear_interrupt
        //read_gpio_status
        //cs42l83_disambiguate_ur_from_int
        //read_gpio_status


        // and re-enabling the headphone component?????
        // igoring all the following for the moment

        // note there was a 7 second delay here - this is recextstop2/2c

        //cs43l83_headset_amp_format_setup (full)
        //cs42l83_configure_int_mclk
        //cs42l83_power_onoff
        //cs42l83_configure_serial_port
        //cs42l83_output_set_input_sample_rate
        //cs42l83_setup_audio_output
        //cs42l83_buffers_onoff
        //cs42l83_set_power_state_on
        //cs42l83_headset_enable_on

        //cs_8409_external_device_unsolicited_response
        //cs_8409_read_status_and_clear_interrupt
        //read_gpio_status
        //read_gpio_status
        //cs42l83_read_status_and_clear_interrupt
        //read_gpio_status
        //cs42l83_read_status_and_clear_interrupt
        //read_gpio_status
        //cs42l83_disambiguate_ur_from_int
        //read_gpio_status
        //cs_8409_read_status_and_clear_interrupt
        //read_gpio_status
        //read_gpio_status
        //cs42l83_read_status_and_clear_interrupt
        //read_gpio_status
        //cs42l83_disambiguate_ur_from_int
        //read_gpio_status


        // then re-disabling!!

        // note there was a 5 second delay here - this is recextstop3

        //cs42l83_headset_enable_off
        //cs42l83_power_off_codec_output
        //cs42l83_headset_rcv_enable_off
        //cs42l83_headset_power_off
        //cs_8409_headset_amp_disable_TDM_proper - full
        //cs42l83_headset_enable_off
        //cs42l83_power_off_codec_output

        //cs_8409_external_device_unsolicited_response
        //cs_8409_read_status_and_clear_interrupt
        //read_gpio_status
        //read_gpio_status
        //cs42l83_read_status_and_clear_interrupt
        //read_gpio_status
        //cs42l83_disambiguate_ur_from_int
        //read_gpio_status

        mycodec_info(codec, "snd_hda_intel: cs_8409_disable_headset_mike_streaming end\n");
}

static void cs_8409_headcapture_real(struct hda_codec *codec)
{
        struct cs8409_apple_spec *spec = codec->spec;

        mycodec_info(codec, "cs_8409_headcapture_real start\n");

        if (spec->headset_enable == 0)
        {
                mycodec_info(codec, "cs_8409_headcapture_real enable 0\n");
        }
        else if (spec->headset_enable == 1)
        {
                mycodec_info(codec, "cs_8409_headcapture_real enable 1\n");
                hda_check_power_state(codec, 0x1a, 11);
                hda_check_power_state(codec, 0x3c, 11);
                cs_8409_enable_headset_mike_streaming(codec);
                hda_check_power_state(codec, 0x1a, 12);
                hda_check_power_state(codec, 0x3c, 12);
        }
        else if (spec->headset_enable == 2)
        {
                mycodec_info(codec, "cs_8409_headcapture_real enable 2\n");
        }

        mycodec_info(codec, "cs_8409_headcapture_real end\n");
}


static void cs_8409_headcapturestop_real(struct hda_codec *codec)
{

        mycodec_info(codec, "cs_8409_headcapturestop_real start\n");

        cs_8409_disable_headset_mike_streaming(codec);

        mycodec_info(codec, "cs_8409_headcapturestop_real end\n");
}



int cs_8409_boot_setup(struct hda_codec *codec)
{
	int err = 0;
        struct cs8409_apple_spec *spec = codec->spec;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 13, 0)
        cancel_delayed_work_sync(&spec->i2c_clk_work);
        mutex_lock(&spec->i2c_mux);
        spec->i2c_clck_enabled = 0;
        mutex_unlock(&spec->i2c_mux);
#endif

        // so it appears we break up the subsystem_id into 2 parts
        // a codec vendor id (16 bits) and a subvendor id (8 bits) plus an assembly id
        // so here the codec vendor is 0x106b, the subvendor id is 0x39 and the assembly id is 0x00
        if (codec->core.subsystem_id == 0x106b3900) {

                        myprintk("snd_hda_intel: cs_8409_boot_setup pre cs_8409_real_config\n");

                        err = cs_8409_real_config(codec);

                        myprintk("snd_hda_intel: cs_8409_boot_setup post cs_8409_real_config\n");

	}
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {

                        myprintk("snd_hda_intel: cs_8409_boot_setup pre cs_8409_real_config\n");
                        err = cs_8409_real_config(codec);

        }
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {

                        err = cs_8409_real_config(codec);

        }
        else {
                codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",codec->core.subsystem_id);
                err = -1;
        }

	return err;
}

static void cs_8409_play_setup(struct hda_codec *codec)
{
        myprintk_dbg("snd_hda_intel: cs_8409_play_setup\n");
        if (codec->core.subsystem_id == 0x106b3900) {

		        cs_8409_play_real(codec);

	}
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {

		        cs_8409_play_real(codec);

	}
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {

		        cs_8409_play_real(codec);

        }
	else {
                codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",codec->core.subsystem_id);
	}
}


static void cs_8409_play_cleanup(struct hda_codec *codec)
{
        myprintk_dbg("snd_hda_intel: cs_8409_play_cleanup\n");
        if (codec->core.subsystem_id == 0x106b3900) {

			cs_8409_playstop_real(codec);

	}
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {

			cs_8409_playstop_real(codec);

	}
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {

			cs_8409_playstop_real(codec);

        }
	else {
		codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",codec->core.subsystem_id);
	}

}


// NOTE - so far all systems use the same inputs for internal mike capturing - not sure if
// there are any subsystem_id differences

static void cs_8409_capture_setup(struct hda_codec *codec)
{
        if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600 || codec->core.subsystem_id == 0x106b3900
                || codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {

		        cs_8409_capture_real(codec);

	}
	else {
                codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",codec->core.subsystem_id);
	}
}


static void cs_8409_capture_cleanup(struct hda_codec *codec)
{
        if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600 || codec->core.subsystem_id == 0x106b3900
                || codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {

                       cs_8409_capturestop_real(codec);

	}
	else {
                codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",codec->core.subsystem_id);
	}

}


static void cs_8409_cs42l83_unsolicited_response_finalize(struct hda_codec *codec, unsigned int res);

static void cs_8409_perform_external_device_unsolicited_responses(struct hda_codec *codec)
{
	struct cs8409_apple_spec *spec = codec->spec;
	struct unsol_item *unsol_entry = NULL;
	struct unsol_item *unsol_temp = NULL;
	if (!list_empty(&spec->unsol_list)) {
		codec_dbg(codec, "cs_8409_perform_external_device_unsolicited_responses UNSOL start\n");
		list_for_each_entry_safe(unsol_entry, unsol_temp, &spec->unsol_list, list)
		{
			list_del_init(&unsol_entry->list);
			// pigs this gets complicated - these might issue other unsol responses
			cs_8409_cs42l83_unsolicited_response_finalize(codec, unsol_entry->res);
			if (unsol_entry->idx >= 0 &&
			    unsol_entry->idx < ARRAY_SIZE(spec->unsol_items_prealloc_used))
				spec->unsol_items_prealloc_used[unsol_entry->idx] = 0;
			memset(unsol_entry, 0, sizeof(struct unsol_item));
		}
		codec_dbg(codec, "cs_8409_perform_external_device_unsolicited_responses UNSOL end\n");
	}
}

void cs_8409_cs42l83_unsolicited_response(struct hda_codec *codec, unsigned int res)
{
	struct cs8409_apple_spec *spec = codec->spec;

	// not clear if want to use the GPIO pins apparently passed in res to determine
	// if want to do interrupt checking here and if no interrupts then to do
	// some other unsolicited response function (not seen any such unsolicited responses yet)
	// without checking the unsolicited block status

	// now think dont need a list - we can only have 1 outstanding unsolicted interrupt request
	// we may get multiple unsolicited interrupt requests - but they all will have same GPIO status (0x26)
	// and we determine the exact interrupt by reading the cs42l83 registers - which we are trying to avoid
	// clashing with other verbs
	// it may be that we get multiple interrupt flags to handle when we do read - not seen so far

	if (spec->block_unsol)
	{
		int itm;
		int new_itm = -1;
		codec_dbg(codec, "cs_8409_cs42l83_unsolicited_response -     UNSOL BLOCKED\n");
		for (itm=0; itm<10; itm++)
			if (spec->unsol_items_prealloc_used[itm] == 0) { new_itm = itm; break; }
		if (new_itm < 0)
		{
			codec_dbg(codec, "cs_8409_cs42l83_unsolicited_response - IGNORING UNSOL RESPONSE!!\n");
			return;
		}
		spec->unsol_items_prealloc_used[new_itm] = 1;
		memset(&(spec->unsol_items_prealloc[new_itm]), 0, sizeof(struct unsol_item));
                spec->unsol_items_prealloc[new_itm].res = res;
                spec->unsol_items_prealloc[new_itm].idx = new_itm;
		list_add_tail(&(spec->unsol_items_prealloc[new_itm].list), &spec->unsol_list);
		codec_dbg(codec, "cs_8409_cs42l83_unsolicited_response - UNSOL response stored\n");
		return;
        }
        else
		codec_dbg(codec, "cs_8409_cs42l83_unsolicited_response - NOT UNSOL BLOCKED\n");

        // so it appears we need to block unsol responses while doing unsol responses
	// this is probably not the way to do this but still havent figured out how to use locking properly
	// as this needs to be interruptible because some of these functions take a long time
	// I think if we get here we cannot have been blocked so list maybe always empty
	// whats not clear is if list_for_each_entry_safe is safe for addition also
	spec->block_unsol = 1;

	cs_8409_cs42l83_unsolicited_response_finalize(codec, res);

	if (!list_empty(&spec->unsol_list))
	{
		mycodec_info(codec, "cs_8409_cs42l83_unsolicited_response - performing blocked responses start\n");
		cs_8409_perform_external_device_unsolicited_responses(codec);
		mycodec_info(codec, "cs_8409_cs42l83_unsolicited_response - performing blocked responses end\n");
	}

	spec->block_unsol = 0;
}

static void cs_8409_cs42l83_unsolicited_response_finalize(struct hda_codec *codec, unsigned int res)
{
	struct cs8409_apple_spec *spec = codec->spec;

	{
		if (spec->headset_phase == 0)
		{
			mycodec_info(codec, "cs_8409_external_device_unsolicited_response_finalize - phase is 0 - skipping\n");
			return;
		}


		// note the data version will only play thro the headphones for a single time
		cs_8409_external_device_unsolicited_response(codec, 0, 1);
	}
}


static void cs_8409_headplay_setup(struct hda_codec *codec)
{
        if (codec->core.subsystem_id == 0x106b3900) {

		        cs_8409_headplay_real(codec);

	}
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {

		        cs_8409_headplay_real(codec);

	}
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {

                        cs_8409_headplay_real(codec);

        }
	else {
                codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",codec->core.subsystem_id);
	}

        // decided this needs moving till all stream setup verbs done

}


static void cs_8409_headplay_cleanup(struct hda_codec *codec)
{
        if (codec->core.subsystem_id == 0x106b3900) {

		        cs_8409_headplaystop_real(codec);

	}
        else if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600) {

		        cs_8409_headplaystop_real(codec);

	}
        else if (codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {

                        cs_8409_headplaystop_real(codec);

        }
	else {
                codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",codec->core.subsystem_id);
	}

        // decided this needs moving till all stream cleanup verbs done

}


// NOTE - so far all systems use the same chip (cs42l83) for headset mike capturing - not sure if
// there are any subsystem_id differences

static void cs_8409_headcapture_setup(struct hda_codec *codec)
{
        if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600 || codec->core.subsystem_id == 0x106b3900
                || codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {

		        cs_8409_headcapture_real(codec);

	}
	else {
                codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",codec->core.subsystem_id);
	}

        // decided this needs moving till all stream setup verbs done

}


static void cs_8409_headcapture_cleanup(struct hda_codec *codec)
{
        if (codec->core.subsystem_id == 0x106b3300 || codec->core.subsystem_id == 0x106b3600 || codec->core.subsystem_id == 0x106b3900
                || codec->core.subsystem_id == 0x106b1000 || codec->core.subsystem_id == 0x106b0f00 || codec->core.subsystem_id == 0x106b0e00) {

		        cs_8409_headcapturestop_real(codec);

	}
	else {
                codec_warn(codec, "UNKNOWN subsystem id 0x%08x\n",codec->core.subsystem_id);
	}

        // decided this needs moving till all stream cleanup verbs done

}


void cs_8409_pcm_playback_pre_prepare_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec,
                               unsigned int stream_tag, unsigned int format, struct snd_pcm_substream *substream,
                               int action)
{
	struct cs8409_apple_spec *spec = codec->spec;

	if (action == HDA_GEN_PCM_ACT_PREPARE) {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 8, 0)
		struct timespec64 curtim;
		ktime_get_real_ts64(&curtim);
#else
		struct timespec curtim;
		getnstimeofday(&curtim);
#endif
		spec->play_init_count++;
		myprintk("snd_hda_intel: command cs_8409_pcm_playback_pre_prepare_hook HOOK PREPARE init %d %d last %lld cur %lld",spec->play_init,spec->play_init_count,spec->last_play_time.tv_sec,curtim.tv_sec);
		if (1) {

			// in the new way we set the stream up here using the passed data
			// - this does not actually update the stream format here but sets the cached parameters
			// so the cs_8409_really_update_stream_format will cause the updates to occur
                        // note we explicitly set the channel id - dont see another way yet

                        cs_8409_store_stream_format(codec, 0x02, stream_tag, format);

                        cs_8409_store_stream_format(codec, 0x03, stream_tag, format);

                        cs_8409_store_stream_format(codec, 0x0a, stream_tag, format);

                        // save number of actual stream channels
                        spec->stream_channels = (substream && substream->runtime) ?
                                                substream->runtime->channels : 2;

			hda_check_power_state(codec, 0x1a, 1);
			hda_check_power_state(codec, 0x3c, 1);
		}

		if (spec->play_init_count == 1) {
			// for the moment have junky test here
			if (spec->jack_present)
			{
				// for the moment I think this works for both MB 14,1 and 14,3 - same hda and headphone chip
				// note that so far only the headphone chip seems to generate unsol responses usually
				spec->block_unsol = 1;
				// we need to split this to deal with capture only setup
				// and capture with play setup
				// note this does mean we setup the mike in a different order to OSX
				// if we are capturing with playing - because the capture setup seems to be done
				// first on Linux and we dont know at that stage if we will be playing
				if (spec->have_mike)
				{
					// actually we always need to do cs_8409_headplay_setup - here we are about to play
					// - what this possibly would allow is the apple way of doing a pre-setup
					// so here we would switch between doing a full setup or a partial setup
					if (spec->headset_play_format_setup_needed)
					{
						cs_8409_headplay_setup(codec);
						spec->headset_play_format_setup_needed = 0;
					}
					// we only setup capturing if we are actually doing capturing
				}
				else
				{
					cs_8409_headplay_setup(codec);
				}
			}
			else {
			        cs_8409_play_setup(codec);
			}
			myprintk("snd_hda_intel: command cs_8409_pcm_playback_pre_prepare_hook setup play called");

			hda_check_power_state(codec, 0x1a, 2);
			hda_check_power_state(codec, 0x3c, 2);


			// I dont now understand how this worked - the codes above ALWAYS reset the stream format
			// to the OSX format
			// and unless I force a stream update here there will be a stream format difference
			// yet it appears it worked - even tho sometimes there was no format update after this routine
			// now I dont know why


			// so we need to force the stream to be re-set here
			// problem is it appears hda_codec caches the stream format and id and only updates if changed
			// and there doesnt seem to be a good way to force an update

			// this routine doesnt seem to be nid specific - so explicitly fix the known nids here
			// no longer needed now we set the stream format correctly above
			// so when snd_hda_multi_out_analog_prepare is called after this routine it should do nothing
			// as we will have cached and set the right format now


			spec->playing = 0;


			spec->play_init = 1;
		} else {
			/* Keep HDA converter stream tag/format/channel mapping synced
			 * across repeated prepare calls (e.g. XRUN recovery) without
			 * re-running heavy I2C amp initialization. */
			if (spec->jack_present) {
				cs_8409_really_update_stream_format(codec, 0x0a, 1, 2, 0);
			} else {
				cs_8409_really_update_stream_format(codec, 0x02, 1, 2, 0);
				cs_8409_really_update_stream_format(codec, 0x03, 1, 2,
								    (spec->stream_channels == 2) ? 0 : 2);
			}
		}
	}
}


void cs_8409_playback_pcm_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec, struct snd_pcm_substream *substream, int action)
{

	struct cs8409_apple_spec *spec;

	if (WARN_ON_ONCE(!codec))
		return;
	spec = codec->spec;

	// so finally getting a handle on ordering here
	// we need to do the OSX setup in the OPEN section
	// as the generic hda format and stream setup is done BEFORE the PREPARE hook
	// (theres a good chance we only need to do this once at least as long as machine doesnt sleep)
	// (or we could just override the prepare function completely)
	// I now think the noise was caused by mis-match between the stream format and the nid setup format
	// (because the generic setup was done before the OSX setup and the actual streamed format is slightly different)
	// (the hda documentation says these really need to match)
	// It appears the 8409 setup can handle at least some differences in the stream format
	// as long as we set the nid to format the kernel is sending
	// certainly seems to handle S24_LE or S32_LE differences (OSX format is always S24_3LE)


	if (action == HDA_GEN_PCM_ACT_OPEN) {
		//struct hda_cvt_setup_apple *p = NULL;
		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook open");
		spec->play_init_count = 0;

		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook open end");
	} else if (action == HDA_GEN_PCM_ACT_PREPARE) {
		// so this comes AFTER the stream format, frequency setup verbs are sent for the pcm stream
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 8, 0)
		struct timespec64 curtim;
		ktime_get_real_ts64(&curtim);
#else
		struct timespec curtim;
		getnstimeofday(&curtim);
#endif
		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook HOOK PREPARE init %d last %lld cur %lld",spec->play_init,spec->last_play_time.tv_sec,curtim.tv_sec);
		//power_chk = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_POWER_STATE, 0);
		// this is where we need to finally unset the block_unsol
		// - which also means this is where we should check for unsolicited responses
		spec->block_unsol = 0;
		if (!list_empty(&spec->unsol_list))
		{
			codec_dbg(codec, "cs_8409_playback_pcm_hook - performing UNSOL responses\n");
			cs_8409_perform_external_device_unsolicited_responses(codec);
		}
		spec->playing = 1;
		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook HOOK PREPARE end");
	} else if (action == HDA_GEN_PCM_ACT_CLEANUP) {
		// so this also comes AFTER the stream format, frequency cleanup verbs are sent for the pcm stream
		int power_chk = 0;
		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook HOOK CLEANUP");
        	power_chk = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_POWER_STATE, 0);
		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook power check 0x01 3 %d", power_chk);
		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook jack_present %d\n",spec->jack_present);
		// for the moment have junky test here
		if (spec->jack_present)
		{
			// for the moment I think this works for both MB 14,1 and 14,3 - same hda and headphone chip
			// note that so far only the headphone chip seems to generate unsol responses usually
			spec->block_unsol = 1;
			// so dont think need to anything about capturing here
			cs_8409_headplay_cleanup(codec);
			spec->headset_play_format_setup_needed = 1;
		}
                else
		        cs_8409_play_cleanup(codec);
		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook done play down");
		spec->block_unsol = 0;
		if (!list_empty(&spec->unsol_list))
		{
			codec_dbg(codec, "cs_8409_playback_pcm_hook - performing UNSOL responses\n");
			cs_8409_perform_external_device_unsolicited_responses(codec);
		}
		spec->play_init_count = 0;
		// not sure of this position yet
		spec->playing = 0;
        	power_chk = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_POWER_STATE, 0);
		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook power check 0x01 4 %d", power_chk);
		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook HOOK CLEANUP end");
	} else if (action == HDA_GEN_PCM_ACT_CLOSE) {
		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook close");
		myprintk("snd_hda_intel: command cs_8409_playback_pcm_hook close end");
	}

}


void cs_8409_pcm_capture_pre_prepare_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec,
                               unsigned int stream_tag, unsigned int format, struct snd_pcm_substream *substream,
                               int action)
{
	struct cs8409_apple_spec *spec = codec->spec;

	if (action == HDA_GEN_PCM_ACT_PREPARE) {
		hda_nid_t nid = cs_8409_get_active_capture_nid(codec, hinfo);

		spec->capture_init_count++;
		myprintk("snd_hda_intel: command cs_8409_pcm_capture_pre_prepare_hook HOOK PREPARE init %d %d",spec->capture_init,spec->capture_init_count);

		// I think this is the same for intmike or headset mike
		cs_8409_store_stream_format(codec, nid, stream_tag, format);

		if (spec->capture_init_count == 1) {
			// for the moment have junky test here
			if (spec->jack_present && spec->have_mike) {
				spec->block_unsol = 1;
				spec->capturing_headset = 1;
				// so it seems if we have a headset mike we always enable the
				// headphones even if just capturing
				if (spec->headset_play_format_setup_needed)
				{
					cs_8409_headplay_setup(codec);
					spec->headset_play_format_setup_needed = 0;
				}
				if (spec->headset_capture_format_setup_needed)
				{
					cs_8409_headcapture_setup(codec);
					spec->headset_capture_format_setup_needed = 0;
				}
			}
			else {
				spec->capturing_headset = 0;
				cs_8409_capture_setup(codec);
			}
			myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook setup capture called");

			spec->capturing = 0;


			spec->capture_init = 1;
		}
	}
}

void cs_8409_capture_pcm_hook(struct hda_pcm_stream *hinfo, struct hda_codec *codec, struct snd_pcm_substream *substream, int action)
{

        //struct cs8409_apple_spec *spec = codec->spec;

        struct cs8409_apple_spec *spec = NULL;

        myprintk_dbg("snd_hda_intel: command cs_8409_capture_pcm_hook HOOK init called");


        myprintk_dbg("snd_hda_intel: command cs_8409_capture_pcm_hook HOOK init post stack");

        if (WARN_ON_ONCE(!codec))
                return;

        myprintk_dbg("snd_hda_intel: command cs_8409_capture_pcm_hook HOOK init  - CODEC NOT NULL");


        spec = codec->spec;


	// so now no setup is done here - we only check for unsolicited responses
	// - we do do cleanup for the CLEANUP action

	if (action == HDA_GEN_PCM_ACT_OPEN) {
		//struct hda_cvt_setup_apple *p = NULL;
		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook open");
		spec->capture_init_count = 0;

		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook open end");
	} else if (action == HDA_GEN_PCM_ACT_PREPARE) {
		// so this comes AFTER the stream format, frequency setup verbs are sent for the pcm stream
		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook HOOK PREPARE init %d",spec->capture_init);
		// this is where we need to finally unset the block_unsol
		// - which also means this is where we should check for unsolicited responses
		spec->block_unsol = 0;
		if (!list_empty(&spec->unsol_list))
		{
			codec_dbg(codec, "cs_8409_capture_pcm_hook - performing UNSOL responses\n");
			cs_8409_perform_external_device_unsolicited_responses(codec);
		}
		spec->capturing = 1;
		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook HOOK PREPARE end");
	} else if (action == HDA_GEN_PCM_ACT_CLEANUP) {
		// so this also comes AFTER the stream format, frequency cleanup verbs are sent for the pcm stream
		int power_chk = 0;
		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook HOOK CLEANUP");
		power_chk = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_POWER_STATE, 0);
		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook power check 0x01 3 %d", power_chk);
		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook jack_present %d\n",spec->jack_present);
		// for the moment have junky test here
		if (spec->capturing_headset)
		{
			// for the moment I think this works for both MB 14,1 and 14,3 - same hda and headphone chip
			// note that so far only the headphone chip seems to generate unsol responses usually
			spec->block_unsol = 1;
			if (spec->headset_capture_format_setup_needed == 0)
			{
				cs_8409_headcapture_cleanup(codec);
				spec->headset_capture_format_setup_needed = 1;
			}
			if (!spec->playing)
			{
				if (spec->headset_play_format_setup_needed == 0)
				{
					cs_8409_headplay_cleanup(codec);
					spec->headset_play_format_setup_needed = 1;
				}
			}
			spec->capturing_headset = 0;
		}
                else
		        cs_8409_capture_cleanup(codec);
		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook done capture down");
		spec->block_unsol = 0;
		if (!list_empty(&spec->unsol_list))
		{
			codec_dbg(codec, "cs_8409_capture_pcm_hook - performing UNSOL responses\n");
			cs_8409_perform_external_device_unsolicited_responses(codec);
		}
		spec->capture_init_count = 0;
		// not sure of this position yet
		spec->capturing = 0;
		power_chk = snd_hda_codec_read(codec, codec->core.afg, 0, AC_VERB_GET_POWER_STATE, 0);
		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook power check 0x01 4 %d", power_chk);
		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook HOOK CLEANUP end");
	} else if (action == HDA_GEN_PCM_ACT_CLOSE) {
		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook close");
		myprintk("snd_hda_intel: command cs_8409_capture_pcm_hook close end");
	}

}


// this version runs all explicit commands as logged on OSX
static int cs_8409_real_config(struct hda_codec *codec)
{
	unsigned int tmpstate1 = -1;
	unsigned int tmpstate2 = -1;
	unsigned int tmpstate3 = -1;
	unsigned int tmpstate4 = -1;

	myprintk("snd_hda_intel: cs8409_real_config");

	cs_8409_boot_setup_real(codec);

	// check what power state of these nodes is - Apple does not do this
	tmpstate1 = hda_sync_power_state_8409(codec, 0x48, AC_PWRST_D0);
	tmpstate2 = hda_sync_power_state_8409(codec, 0x49, AC_PWRST_D0);
	tmpstate3 = hda_sync_power_state_8409(codec, 0x4a, AC_PWRST_D0);
	tmpstate4 = hda_sync_power_state_8409(codec, 0x4b, AC_PWRST_D0);

	myprintk("snd_hda_intel: cs8409_real_config power 0x48 %d 0x49 %d 0x4a %d 0x4b %d\n",tmpstate1,tmpstate2,tmpstate3,tmpstate4);

	myprintk("snd_hda_intel: cs8409_real_config end");

	return 0;
}
