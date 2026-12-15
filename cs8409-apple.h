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

#include <linux/timer.h>
#include <linux/bitops.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/input-event-codes.h>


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

/* Internal cross-file prototypes: cs8409-apple.c */
const struct cs8409_apple_model *cs8409_apple_lookup_model(unsigned int subsystem_id);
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
	struct cs8409_spec *spec = codec->spec;

	return cs8409_i2c_read(spec->scodecs[CS8409_CODEC0], reg);
}

static inline int cs42l83_i2c_write(struct hda_codec *codec, unsigned int reg,
				    unsigned int val)
{
	struct cs8409_spec *spec = codec->spec;

	return cs8409_i2c_write(spec->scodecs[CS8409_CODEC0], reg, val);
}

static inline int cs42l83_i2c_update_bits(struct hda_codec *codec,
					  unsigned int reg, unsigned int mask,
					  unsigned int val)
{
	struct cs8409_spec *spec = codec->spec;

	return cs8409_i2c_update_bits(spec->scodecs[CS8409_CODEC0], reg, mask, val);
}

static inline int cs42l83_i2c_bulk_write(struct hda_codec *codec,
					 const struct cs8409_i2c_param *seq,
					 int count)
{
	struct cs8409_spec *spec = codec->spec;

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
