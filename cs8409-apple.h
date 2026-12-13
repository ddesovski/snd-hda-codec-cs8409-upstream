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

//#include <linux/ctype.h>
#include <linux/timer.h>
#include <linux/bitops.h>
#include <linux/mutex.h>
#include <linux/sched.h>

#include <linux/version.h>
#include <linux/input-event-codes.h>


// define some explicit debugging print functions
// under flag control so can be easily turned off


#ifdef MYSOUNDDEBUGFULL
#define mycodec_info(codec, fmt, args...) \
        dev_info(hda_codec_dev(codec), fmt, ##args)
#define mycodec_i2c_info(codec, fmt, args...) \
        dev_info(hda_codec_dev(codec), fmt, ##args)
#define mydev_info(codecdev, fmt, args...) \
        dev_info(codecdev, fmt, ##args)
#define mycodec_dbg(codec, fmt, args...) \
        dev_info(hda_codec_dev(codec), fmt, ##args)
#define myprintk_dbg(fmt, args...) \
        printk(fmt, ##args)
#define myprintk(fmt, args...) \
        printk(fmt, ##args)
#else
#define mycodec_dbg(...) do { } while (0)
#define myprintk_dbg(...) do { } while (0)
#ifdef MYSOUNDDEBUG
#define mycodec_info(codec, fmt, args...) \
        dev_info(hda_codec_dev(codec), fmt, ##args)
#define mycodec_i2c_info(codec, fmt, args...) \
        dev_info(hda_codec_dev(codec), fmt, ##args)
#define mydev_info(codecdev, fmt, args...) \
        dev_info(codecdev, fmt, ##args)
#define myprintk(fmt, args...) \
        printk(fmt, ##args)
#else
#define mycodec_info(...) do { } while (0)
#define mycodec_i2c_info(...) do { } while (0)
#define mydev_info(...) do { } while (0)
#define myprintk(...) do { } while (0)
#endif
#endif


/*

     info for enum for checking initial assignment

enum {
        AC_JACK_LINE_OUT,                 0x0
        AC_JACK_SPEAKER,                  0x1
        AC_JACK_HP_OUT,                   0x2
        AC_JACK_CD,                       0x3
        AC_JACK_SPDIF_OUT,                0x4
        AC_JACK_DIG_OTHER_OUT,            0x5
        AC_JACK_MODEM_LINE_SIDE,          0x6
        AC_JACK_MODEM_HAND_SIDE,          0x7
        AC_JACK_LINE_IN,                  0x8
        AC_JACK_AUX,                      0x9
        AC_JACK_MIC_IN,                   0xa
        AC_JACK_TELEPHONY,                0xb
        AC_JACK_SPDIF_IN,                 0xc
        AC_JACK_DIG_OTHER_IN,             0xd
        AC_JACK_OTHER = 0xf,              0xf
};
 */


/*

        it appears from the cs42l42 definitions in patch_cs8409.h that
        each nid is associated with a specific Audio Serial Port

        nids as used in Apple
        output
        speaker       0x002 -> 0x024   CS8409_PIN_ASP1_OUT_A -> CS8409_PIN_ASP1_TRANSMITTER_A
        speaker       0x003 -> 0x025   CS8409_PIN_ASP1_OUT_B -> CS8409_PIN_ASP1_TRANSMITTER_B
        headphones    0x00a -> 0x02c   CS8409_PIN_ASP2_OUT_A -> CS8409_PIN_ASP2_TRANSMITTER_A
        input
        headset mike  0x03c -> 0x01a   CS8409_PIN_ASP2_RECEIVER_A -> CS8409_PIN_ASP2_IN_A
        macbook pros
        internal mike 0x044 -> 0x022   CS8409_PIN_DMIC1_IN -> CS8409_PIN_DMIC1
        linein        0x045 -> 0x023   CS8409_PIN_DMIC2_IN -> CS8409_PIN_DMIC2
        imacs
        linein        0x044 -> 0x022   CS8409_PIN_DMIC1_IN -> CS8409_PIN_DMIC1
        internal mike 0x045 -> 0x023   CS8409_PIN_DMIC2_IN -> CS8409_PIN_DMIC2

 */


/* CS8409 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 13, 0)
// for the moment leave my old definition names but map to the new module enum values
#define CS8409_IDX_DEV_CFG     CS8409_PIN_AFG
#define CS8409_VENDOR_NID      CS8409_PIN_VENDOR_WIDGET
#define CS8409_BEEP_NID        CS8409_PIN_BEEP_GEN
#else
#define CS8409_IDX_DEV_CFG     0x01
#define CS8409_VENDOR_NID      0x47
#define CS8409_BEEP_NID        0x46
#endif


#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 13, 0)

// nid devs based on Dell fixups
#define CS8409_CS42L83_HP_PIN_NID                       CS8409_PIN_ASP2_TRANSMITTER_A
#define CS8409_CS42L83_HP_MIC_PIN_NID                   CS8409_PIN_ASP2_RECEIVER_A
#define CS8409_CS42L83_MACBOOK_MIC_PIN_NID              CS8409_PIN_DMIC1_IN
#define CS8409_CS42L83_MACBOOK_LINEIN_PIN_NID           CS8409_PIN_DMIC2_IN
#define CS8409_CS42L83_IMAC_MIC_PIN_NID                 CS8409_PIN_DMIC2_IN
#define CS8409_CS42L83_IMAC_LINEIN_PIN_NID              CS8409_PIN_DMIC1_IN
#define CS8409_CS42L83_MACBOOK_LINEIN_ADC_PIN_NID       CS8409_PIN_DMIC2
#define CS8409_CS42L83_IMAC_LINEIN_ADC_PIN_NID          CS8409_PIN_DMIC1

// add in coding based on Dell fixups

#define CS42L83_I2C_ADDR	0x90	// for some reason given as (0x48 << 1)
#define CS8409_CS42L83_RESET	0x02	// gpio interrupt mask - see cs42l83_external_control_GPIO
#define CS8409_CS42L83_INT	0x01	// gpio interrupt mask

#else

#define CS8409_CS42L83_HP_PIN_NID                       0x2c
#define CS8409_CS42L83_HP_MIC_PIN_NID                   0x3c
#define CS8409_CS42L83_MACBOOK_MIC_PIN_NID              0x44
#define CS8409_CS42L83_MACBOOK_LINEIN_PIN_NID           0x45
#define CS8409_CS42L83_IMAC_MIC_PIN_NID                 0x45
#define CS8409_CS42L83_IMAC_LINEIN_PIN_NID              0x44
#define CS8409_CS42L83_MACBOOK_LINEIN_ADC_PIN_NID       0x23
#define CS8409_CS42L83_IMAC_LINEIN_ADC_PIN_NID          0x22

#endif


#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 13, 0)


#endif

/*

        register mask values collated from Microsoft cs4208_39.inf file plus the new Dell cs8409 module

        CS8409_DEV_CFG1,                // reg 0x00
               0xb008     +PLL1/2_EN, +I2C_EN - .inf file
               0xb000     +PLL1/2_EN          - .inf file
               0x9008     +PLL1_EN, +I2C_EN   - .inf file
               0x9000     +PLL1_EN            - .inf file
        CS8409_DEV_CFG2,                // reg 0x01
               0x0006     ASP1/2_EN = 0, ASP1/2_STP = 1
               0x0066     ASP1/2_EN = 1, ASP1/2_STP = 1
               0x0022     ASP1_EN = 1, ASP1_STP = 1 ?
               0x0044     ASP2_EN = 1, ASP2_STP = 1 ?
               0x0200     seen in Apple but unknown
        CS8409_DEV_CFG3,                // reg 0x02
               0x0a80     ASP1/2_BUS_IDLE=10, +GPIO_I2C
               0x0280     seen in Apple ASP1_BUS_IDLE=10?, +GPIO_I2C
        CS8409_ASP1_CLK_CTRL1,          // reg 0x03
               0x8000     ASP1: LCHI = 00h
        CS8409_ASP1_CLK_CTRL2,          // reg 0x04
               0x28ff     ASP1: MC/SC_SRCSEL=PLL1, LCPR=FFh
        CS8409_ASP1_CLK_CTRL3,          // reg 0x05
               0x0062     ASP1: MCEN=0, FSD=011, SCPOL_IN/OUT=0, SCDIV=1:4
               0b0110 0b0010
                          so FSD = 0x0060
               0x005a     ASP1: MCEN = 0, FSD = 010, SCPOL_IN/OUT = 1, SCDIV = 1:4
               0b0101 0b1010
                          so FSD = 0x0040, SCPOL_IN/OUT = 0x0010 or 0x0008?, SCDIV = 0x0002
               0x0001     seen in Apple but what bit is this?? MCEN??
        CS8409_ASP2_CLK_CTRL1,          // reg 0x06
               0x8000     ASP1: LCHI = 00h
        CS8409_ASP2_CLK_CTRL2,          // reg 0x07
               0x283f     ASP2: MC/SC_SRCSEL=PLL1, LCPR=3Fh
        CS8409_ASP2_CLK_CTRL3,          // reg 0x08
               0x805c     ASP2: 5050=1, MCEN=0, FSD=010, SCPOL_IN/OUT=1, SCDIV=1:16
               0b0101 0b1100
                          5050 = 0x8000?, FSD = 0x0040, SCPOL_IN/OUT = 0x0010 or 0x0008?, SCDIV=1:16 = 0x0004?
        CS8409_DMIC_CFG,                // reg 0x09
               0x0023     DMIC1_MO=10b, DMIC1/2_SR=1
               0x0033     seen in Apple
               0x00b3     seen in Apple
               0x01b3     seen in Apple
        CS8409_BEEP_CFG,                // reg 0x0a

        ASP2_Rx_NULL_INS_RMV,           // reg 0x11
               0x0001     seen in Apple
        ASP2_Rx_RATE1,                  // reg 0x12
               0xaccc     seen in Apple
        ASP2_Tx_NULL_INS_RMV,           // reg 0x14
               0x0100     seen in Apple
        ASP2_Tx_RATE1,                  // reg 0x15
               0xaaaa     seen in Apple
        ASP1_SYNC_CTRL,                 // reg 0x17
               0x0000     seen in Apple sync converters
               0x0001     seen in Apple sync converters
               0x0002     seen in Apple sync converters
               0x0003     seen in Apple sync converters
        ASP2_SYNC_CTRL,                 // reg 0x18
               0x0000     seen in Apple sync converters

        the following registers are defined per output nid
        from A to H for  nid 0x02 to 0x09 ASP1
        from A to H for  nid 0x0a to 0x11 ASP2
        the following registers are defined per input nid
        from A to H for  nid 0x12 to 0x19 ASP1
        from A to H for  nid 0x1a to 0x21 ASP2

        ASP1_A_TX_CTRL1                 // reg 0x19
               nide 0x02
               0x0800     seen in Apple - on
               0x8800     seen in Apple - off
        ASP1_A_TX_CTRL2                 // reg 0x1a
               nide 0x02
               0x0820     seen in Apple - on
               0x8820     seen in Apple - off
        ASP1_B_TX_CTRL1,                // reg 0x1b
               nide 0x03
               0x0840     seen in Apple - on
               0x8840     seen in Apple - off
        ASP1_B_TX_CTRL2,                // reg 0x1c
               nide 0x03
               0x0860     seen in Apple - on
               0x8860     seen in Apple - off

        ASP2_A_TX_CTRL1,                // reg 0x29
               nide 0x0a
               0x0800     seen in Apple - on
               0x8800     seen in Apple - off
        ASP2_A_TX_CTRL2,                // reg 0x2a
               nide 0x0a
               0x0820     seen in Apple - on
               0x8820     seen in Apple - off

        ASP2_A_RX_CTRL1,                // reg 0x49
               nide 0x1a
               0x0800     seen in Apple - on
               0x8800     seen in Apple - off
        ASP2_A_RX_CTRL2,                // reg 0x4a
               nide 0x1a
               0x0820     seen in Apple - on
               0x8820     seen in Apple - off

        CS8409_ASP1_INTRN_STS,          // reg 0x6b
               0x001f     seen in Apple
        CS8409_ASP2_INTRN_STS,          // reg 0x6c
               0x001f     seen in Apple

        CS8409_ASP_UNS_RESP_MASK,       // reg 0x71
               0x400f     seen in Apple
               0x800f     seen in Apple
               0xc00f     seen in Apple

        CS8409_PAD_CFG_SLW_RATE_CTRL    // reg 0x82
               it appears to contain 2 sort of separate items - the ASP1 and ASP2 enables and the DMIC1/DMIC2 SCL enables
               0xfc03     ASP1/2_xxx_EN=1, ASP1/2_MCLK_EN=0, DMIC1/2_SCL_EN=1 (was DMIC1_SCL_EN in comments but thinks thats wrong given below)
               0xfc01     (ASP1/2_xxx_EN = 1, ASP1/2_MCLK_EN = 0, DMIC1_SCL_EN = 1)
               0xff03     (ASP1/2_xxx_EN = 1, DMIC1/2_SCL_EN = 1)
               0xfd02     (ASP1/2_xxx_EN = 1, ASP1_MCLK_EN = 1, ASP2_MCLK_EN = 0, DMIC2_SCL_EN = 1)
               0xfe03     (ASP1/2_xxx_EN = 1, ASP1_MCLK_EN = 0, ASP2_MCLK_EN = 1, DMIC1/2_SCL_EN = 1)
                          so (ASP1_MCLK_EN is 0x0100 and ASP2_MCLK_EN is 0x0200)
               from the OSX codes we seem to have
               0xa800     ASP2_xxx_EN = 1, ASP1/2_MCLK_EN = 0
               0x5400     ASP1_xxx_EN = 1, ASP1/2_MCLK_EN = 0


 */

/*

        Interrupt analysis (mainly from cs42l42 manual)

        actual button presses are 0x01, 0x02 and button release 0x10
        for 0x1b7c 0x02 is a short release for buttons, 0x08 is reserved
        the mask bits for 0x1b7a seem to be 0xe7 for button detect defining 0x18 as the button detect interrupt(s)
        and 0xdc for actual button interrupts
        (0x1b79 is mask, 0x1b7b status; 0x1b7a is mask, 0x1b7c is presumed status, 0x131b is mask, 0x1308 status,
         0x1320 is mask, 0x130f status)

        0x1b79 Detect Interrupt Mask 1
               0x80     M_HSBIAS_SENSE
               0x40     M_TIP_SENSE_PLUG
	       0x20     M_TIP_SENSE_UNPLUG
        0x1b7b Detect Interrupt Status 1 - assumed - not documented in cs42l42 but listed in fig 4-45
               0x80     M_HSBIAS_SENSE - assumed
               0x40     M_TIP_SENSE_PLUG - assumed
	       0x20     M_TIP_SENSE_UNPLUG - assumed
        0x1b7a Detect Interrupt Mask 2 (Buttons)
               cs42l42 values documented:
               0x80     M_DETECT_TRUE_FALSE
               0x40     M_DETECT_FALSE_TRUE
               0x04     M_HSBIAS_HIZ
               0x02     M_SHORT_RELEASE
               0x01     M_SHORT_DETECTED
               OSX button masks seen are 0xff, 0xe7 and 0xdc
                        so for 0xe7 mask status bits are 0x18
                        so for 0xdc mask status bits are 0x23
                        bits 0x38 are not documented for cs42l42
               0xe7     is used for button detection
               0xdc     is used for button responses
        0x1b7c Detect Interrupt Status 2 (Buttons)
                        - cs42l42 documents a 0x130a as Detect Interrupt Status 2
                          no such register ever used on OSX
                          assuming this is a difference for the cs42l83
               0x80     M_DETECT_TRUE_FALSE
               0x40     M_DETECT_FALSE_TRUE
               0x04     M_HSBIAS_HIZ
               0x02     M_SHORT_RELEASE
               0x01     M_SHORT_DETECTED
               OSX status values seen
               0x0a     after 0xe7 mask set
               0x40     pre configure button response mask
               0x04     pre disable button interrupts
        0x1b78 Detect Status 2 - seems to be associated with buttons and/or mike
               0x02     HS_TRUE - cs42l42
               0x01     SHORT_TRUE - cs42l42
               OSX values seen
               0x40     button detect
               0x02     mike sense
               new values seen for imacs with non-Apple headsets
               0x20     button detect??
        0x131b Codec Interrupt Mask
               0x02     M_HSDET_AUTO_DONE
               0x01     M_PDN_DONE
        0x1308 Codec Interrupt Status
               0x02     M_HSDET_AUTO_DONE
               0x01     M_PDN_DONE
        0x1320 Tip/Ring Sense Plug/Unplug Interrupt Mask
               0x08     M_TS_UNPLUG
               0x04     M_TS_PLUG
               0x02     M_RS_UNPLUG
               0x01     M_RS_PLUG
        0x130f Tip/Ring Sense Plug/Unplug Interrupt Status
               0x08     M_TS_UNPLUG
               0x04     M_TS_PLUG
               0x02     M_RS_UNPLUG
               0x01     M_RS_PLUG

        register 0x1b7b:

        TIP_SENSE_PLUG 0x40
        TIP_SENSE_UNPLUG 0x20

        BUTTON_DOWN_PRESS 0x1
        BUTTON_UP_PRESS 0x2
        BUTTON_RELEASE 0x10

        BUTTONS (BUTTON_UP_PRESS | BUTTON_DOWN_PRESS)

        register 0x1b7c:

        BUTTON_DETECT_MAIN 0x18  // we only see 0x08 but the mask allows for these 2 bits

        register 0x1b78:

        BUTTON_DETECT_MASK 0x60 // now seen 2 bits used - plausibly depends if Apple with buttons (0x40) or non-Apple with buttons (0x20)
        BUTTON_DETECT1 0x40
        BUTTON_DETECT2 0x20
        MIKE_CONNECT 0x02

        register 0x131b:

        HSDET_AUTO_DONE 0x02
        PDN_DONE 0x01


 */


/*
 */

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 13, 0)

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

struct cs8409_apple_spec {
	struct hda_gen_spec gen;

	unsigned int gpio_mask;
	unsigned int gpio_dir;
	unsigned int gpio_data;
	unsigned int gpio_eapd_hp; /* EAPD GPIO bit for headphones */
	unsigned int gpio_eapd_speaker; /* EAPD GPIO bit for speakers */

	/* CS421x */
	unsigned int spdif_detect:1;
	unsigned int spdif_present:1;
	unsigned int sense_b:1;
	hda_nid_t vendor_nid;

        /* digital beep */
        hda_nid_t beep_nid;

	/* for MBP SPDIF control */
	int (*spdif_sw_put)(struct snd_kcontrol *kcontrol,
			    struct snd_ctl_elem_value *ucontrol);

	// so it appears we have "concurrency" in the linux HDA code
	// in that if unsolicited responses occur which perform extensive verbs
	// the hda verbs are intermixed with eg extensive start playback verbs
	// on OSX we appear to have blocks of verbs during which unsolicited responses
	// are logged but the unsolicited verbs occur after the verb block
	// this flag is used to flag such verb blocks and the list will store the
	// responses
	// we use a pre-allocated list - if we have more than 10 outstanding unsols
	// we will drop
	// not clear if mutexes would be the way to go
	int block_unsol;
	struct list_head unsol_list;
	struct unsol_item unsol_items_prealloc[10];
	int unsol_items_prealloc_used[10];

	// add in specific nids for the intmike and linein as they seem to swap
	// between macbook pros (14,3) and imacs (18,3)
	int intmike_nid;
	int linein_nid;
	int intmike_adc_nid;
	int linein_amp_nid;

	// the following flag bits also need swapping
	int reg9_intmike_dmic_mo;
	int reg9_linein_dmic_mo;
	int reg82_intmike_dmic_scl;
	int reg82_linein_dmic_scl;


        // add explicit stream format store entries as per hda_codec using a local definition
        // of hda_cvt_setup (which is local to hda_codec.c)
        // also use explicit nid versions
        // (except that means either need explicit functions for each nid or have to lookup
        //  nid each time want to use in a generic function with nid argument)
        struct hda_cvt_setup_apple nid_0x02;
        struct hda_cvt_setup_apple nid_0x03;
        struct hda_cvt_setup_apple nid_0x0a;
        struct hda_cvt_setup_apple nid_0x22;
        struct hda_cvt_setup_apple nid_0x23;
        struct hda_cvt_setup_apple nid_0x1a;


	// new item to deal with jack presence as Apple seems to have barfed
	// the HDA spec by using a separate headphone chip
	int jack_present;

	// save the type of headphone connected
	int headset_type;

	// if headphone has mike or not
	int have_mike;

	// if headphone has buttons or not
	int have_buttons;

        // current stream channel count
        int stream_channels;

	// set when playing for plug/unplug events while playing
	int playing;

	// set when capturing for plug/unplug events while capturing
	int capturing;
	int capturing_headset;
	unsigned int spk_vol[2];   /* TAS5764L hardware volume L/R (0x00..0xcf) */
	unsigned int spk_mute[2];  /* TAS5764L hardware mute L/R (0=unmuted, 1=muted) */
	unsigned int hp_vol[2];    /* CS42L83 hardware volume L/R (0..63, 63=0dB, 0=mute) */
	unsigned int hp_mute[2];   /* CS42L83 hardware mute L/R (0=unmuted, 1=muted) */

	// changing coding - OSX sets up the format on plugin
	// then does some minimal setup when start play
	// initial coding delayed any format setup till actually play
	// this works for no mike but not for mike - we need to initialize
	// the mike on plugin
	// this flag will be set when we have done the format setup
	// so know if need to do it on play or not
	// now need 2 flags - one for play and one for capture
	int headset_play_format_setup_needed;
	int headset_capture_format_setup_needed;

	int headset_presetup_done;


	// this is new item for dealing with headset plugins
	// so can distinguish which phase we are in if have multiple interrupts
	// now primarily used to indicate if booted with headset plugged in
	int headset_phase;

	// another dirty hack item to manage the different headset enable codes
	int headset_enable;

	int play_init;
	int capture_init;
	int play_init_count;
	int capture_init_count;

	// new item to limit times we redo unmute/play
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 8, 0)
	struct timespec64 last_play_time;
#else
	struct timespec last_play_time;
#endif
	// record the first play time - we have a problem there
	// some initial plays that I dont understand - so skip any setup
	// till sometime after the first play
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 8, 0)
	struct timespec64 first_play_time;
#else
	struct timespec first_play_time;
#endif

	struct mutex apple_mutex;
	struct task_struct *apple_mutex_owner;
};
#endif


#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 13, 0)
#define cs8409_apple_spec cs8409_spec
#endif


// coding copied from hda_generic.c to print the nid path details


/* Internal cross-file prototypes: cs8409-apple.c */
hda_nid_t cs_8409_get_active_capture_nid(struct hda_codec *codec,
						struct hda_pcm_stream *hinfo);
void cs_8409_cs42l83_mark_jack(struct hda_codec *codec);
void cs_8409_cs42l83_jack_report_sync(struct hda_codec *codec);

/* Internal cross-file prototypes: cs8409-apple-i2c.c */
unsigned int hda_sync_power_state_8409(struct hda_codec *codec,
                                         hda_nid_t nid,
                                         unsigned int power_state);
unsigned int hda_set_node_power_state(struct hda_codec *codec, hda_nid_t nid, unsigned int power_state);
void hda_check_power_state(struct hda_codec *codec, hda_nid_t nid, int flagint);
unsigned int cs_8409_vendor_coef_get(struct hda_codec *codec, unsigned int idx);
void cs_8409_vendor_coef_set(struct hda_codec *codec, unsigned int idx,
                                      unsigned int coef);
unsigned int cs_8409_vendor_i2cRead(struct hda_codec *codec, unsigned int i2c_address,
                                            unsigned int i2c_reg, unsigned int paged);
unsigned int cs_8409_vendor_i2cWrite(struct hda_codec *codec, unsigned int i2c_address,
                                      unsigned int i2c_reg, unsigned int i2c_data, unsigned int paged);
unsigned int cs_8409_vendor_i2cWriteMask(struct hda_codec *codec, unsigned int i2c_address,
                                      unsigned int i2c_reg, unsigned int i2c_mask, unsigned int i2c_data, unsigned int paged);
void snd_hda_coef_item(struct hda_codec *codec, u16 write_flag, hda_nid_t nid, u32 idx, u32 param, u32 retdata, int srcidx);
int snd_hda_coef_item_check(struct hda_codec *codec, u16 write_flag, hda_nid_t nid, u32 idx, u32 param, u32 retdata, int srcidx);
void snd_hda_coef_item_masked(struct hda_codec *codec, u16 write_flag, hda_nid_t nid, u32 idx, u32 param, u32 mask, u32 retdata, u32 srcval, int srcidx);
unsigned int snd_hda_codec_read_check(struct hda_codec *codec, hda_nid_t nid, int flags, unsigned int verb, unsigned int parm, unsigned int check_val, int srcidx);
void snd_hda_double_reset(struct hda_codec *codec);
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
void cs42l83_external_control_GPIO(struct hda_codec *codec,int mask);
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
