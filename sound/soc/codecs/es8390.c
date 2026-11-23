/*
 * es8390.c  --  ES8390 ALSA SoC Audio Codec
 *
 * Copyright (C) 2024 Everest Semiconductor Co., Ltd
 *
 * Authors:  Michael Zhang (zhangyi@everest-semi.com)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */

#include <linux/clk.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/regmap.h>
#include <sound/core.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/tlv.h>
#include <sound/soc.h>

#include "es8390.h"


/* codec private data */

struct	es8390_private {
	struct regmap *regmap;
	struct clk *mclk;
	unsigned int sysclk;
	struct delayed_work state_work;
	int mastermode;
	bool adcinv;
	bool dacinv;
	struct mutex lock;

	u8 adc_slot;
	u8 dac_slot;
	int dmic;
	u8 mclk_src;
	enum snd_soc_bias_level bias_level;
};

static bool es8390_volatile_register(struct device *dev,
			unsigned int reg)
{
	if ((reg  <= 0xff))
		return true;
	else
		return false;
}

static const DECLARE_TLV_DB_SCALE(dac_vol_tlv, -9550, 50, 0);
static const DECLARE_TLV_DB_SCALE(adc_vol_tlv, -9550, 50, 0);
static const DECLARE_TLV_DB_SCALE(pga_vol_tlv, 0, 300, 0);
static const DECLARE_TLV_DB_SCALE(mix_vol_tlv, -9500, 100, 0);
static const DECLARE_TLV_DB_SCALE(alc_target_tlv, -3200, 200, 0);
static const DECLARE_TLV_DB_SCALE(alc_max_level, -3200, 200, 0);

static const char *const alc[] = {
	"ALC OFF",
	"ADCR ALC ON",
	"ADCL ALC ON",
	"ADCL & ADCL ALC ON",
};

static const char *const ramprate[] = {
	"0.125db/1  LRCK",
	"0.125db/4  LRCK",
	"0.125db/8  LRCK",
	"0.125db/16  LRCK",
	"0.125db/32  LRCK",
	"0.125db/64  LRCK",
	"0.125db/128  LRCK",
	"0.125db/256  LRCK",
	"0.125db/512  LRCK",
	"0.125db/1024  LRCK",
	"0.125db/2048  LRCK",
	"0.125db/4096  LRCK",
	"0.125db/8192  LRCK",
	"0.125db/16384  LRCK",
	"0.125db/32768  LRCK",
	"0.125db/65536  LRCK",
};

static const char *const winsize[] = {
	"2 LRCK",
	"4  LRCK",
	"8  LRCK",
	"16  LRCK",
	"32  LRCK",
	"64  LRCK",
	"128  LRCK",
	"256  LRCK",
	"512  LRCK",
	"1024  LRCK",
	"2048  LRCK",
	"4096  LRCK",
	"8192  LRCK",
	"16384  LRCK",
	"32768  LRCK",
	"65536  LRCK",
};

static const struct soc_enum alc_enable =
	SOC_ENUM_SINGLE(ES8390_ALC_ON_REG2B, 5, 4, alc);
static const struct soc_enum alc_ramprate =
	SOC_ENUM_SINGLE(ES8390_ALC_CTL_REG29, 4, 16, ramprate);
static const struct soc_enum alc_winsize =
	SOC_ENUM_SINGLE(ES8390_ALC_CTL_REG29, 0, 16, winsize);

static const char *es8390_outl_mux_txt[] = {
	"normal",
	"DAC2 channel to DAC1 channel",
};

static const char *es8390_outr_mux_txt[] = {
	"normal",
	"DAC1 channel to DAC2 channel",
};

static const char *es8390_dmic_mux_txt[] = {
	"AMIC",
	"DMIC",
};

static const unsigned int es8390_outl_mux_values[] = {
	0, 1
};

static const unsigned int es8390_outr_mux_values[] = {
	0, 1
};

static const unsigned int es8390_dmic_mux_values[] = {
	0, 3
};

static const struct soc_enum es8390_outl_mux_enum =
	SOC_VALUE_ENUM_SINGLE(ES8390_DAC_MIX_REG44, 5, 1,
			ARRAY_SIZE(es8390_outl_mux_txt), es8390_outl_mux_txt,
			es8390_outl_mux_values);

static const struct snd_kcontrol_new es8390_outl_mux_controls =
	SOC_DAPM_ENUM("OUTL MUX", es8390_outl_mux_enum);

static const struct soc_enum es8390_outr_mux_enum =
	SOC_VALUE_ENUM_SINGLE(ES8390_DAC_MIX_REG44, 4, 1,
			ARRAY_SIZE(es8390_outr_mux_txt), es8390_outr_mux_txt,
			es8390_outr_mux_values);

static const struct snd_kcontrol_new es8390_outr_mux_controls =
	SOC_DAPM_ENUM("OUTR MUX", es8390_outr_mux_enum);

static const struct soc_enum es8390_dmic_mux_enum =
	SOC_VALUE_ENUM_SINGLE(ES8390_DMIC_EN_REG6D, 6, 3,
			ARRAY_SIZE(es8390_dmic_mux_txt), es8390_dmic_mux_txt,
			es8390_dmic_mux_values);

static const struct snd_kcontrol_new es8390_dmic_mux_controls =
	SOC_DAPM_ENUM("ADC MUX", es8390_dmic_mux_enum);


static const struct snd_kcontrol_new es8390_left_mixer_controls[] = {
	SOC_DAPM_SINGLE("DACR DACL Mixer", ES8390_DAC_MIX_REG44, 3, 1, 0),
};

static const struct snd_kcontrol_new es8390_right_mixer_controls[] = {
	SOC_DAPM_SINGLE("DACL DACR Mixer", ES8390_DAC_MIX_REG44, 2, 1, 0),
};


static const struct snd_kcontrol_new es8390_adc_mixer_controls[] = {
	SOC_DAPM_SINGLE("DACL ADCL Mixer", ES8390_ADC_RESET_REG31, 7, 1, 0),
	SOC_DAPM_SINGLE("DACR ADCR Mixer", ES8390_ADC_RESET_REG31, 6, 1, 0),
};

/* Keep the mixer names used by the Orange Pi audio tools. */
static const char * const es8390_mic_texts[] = {
	"Disabled", "Board MIC", "Headset MIC",
};

static const unsigned int es8390_mic_values[] = { 0, 2, 1 };

static SOC_VALUE_ENUM_SINGLE_DECL(es8390_mic_enum, ES8390_ADC_MODE_REG23,
				 4, 3, es8390_mic_texts, es8390_mic_values);

static const struct snd_kcontrol_new es8390_snd_controls[] = {
	SOC_SINGLE_TLV("ADCL Capture Volume", ES8390_ADCL_VOL_REG27, 0, 0xFF, 0, adc_vol_tlv),
	SOC_SINGLE_TLV("ADCR Capture Volume", ES8390_ADCR_VOL_REG28, 0, 0xFF, 0, adc_vol_tlv),
	SOC_SINGLE_TLV("ADCL PGA Volume", ES8390_MIC1_GAIN_REG72, 0, 0x0E, 0, pga_vol_tlv),
	SOC_SINGLE_TLV("ADCR PGA Volume", ES8390_MIC2_GAIN_REG73, 0, 0x0E, 0, pga_vol_tlv),

	SOC_ENUM("ALC Capture Switch", alc_enable),
	SOC_SINGLE_TLV("ALC Capture Target Level", ES8390_ALC_TARGET_REG2C,
			0, 0x0f, 0, alc_target_tlv),
	SOC_SINGLE_TLV("ALC Capture Max Gain", ES8390_ALC_GAIN_REG2D,
			0, 0x0f, 0, alc_max_level),
	SOC_ENUM("ADC Ramp Rate", alc_ramprate),
	SOC_ENUM("ALC Capture Winsize", alc_winsize),
	SOC_DOUBLE("ADC OSR Volume ON", ES8390_ADC_MUTE_REG2F, 6, 7, 1, 0),
	SOC_SINGLE_TLV("ADC OSR Volume", ES8390_OSR_VOL_REG26, 0, 0xFF, 0, adc_vol_tlv),

	SOC_SINGLE_TLV("DACL Playback Volume", ES8390_DACL_VOL_REG46, 0, 0xFF, 0, dac_vol_tlv),
	SOC_SINGLE_TLV("DACR Playback Volume", ES8390_DACR_VOL_REG47, 0, 0xFF, 0, dac_vol_tlv),
	SOC_SINGLE_TLV("ADC2DAC Mixer Volume", ES8390_MIX_VOL_REG48, 0, 0x7F, 0, mix_vol_tlv),

	SOC_SINGLE("Mix ADCR And DACR to DACR", ES8390_DAC_MIX_REG44, 0, 1, 0),
	SOC_SINGLE("Mix ADCL And DACL to DACL", ES8390_DAC_MIX_REG44, 1, 1, 0),
	SOC_ENUM("ADC MIC Select", es8390_mic_enum),
};

static const struct snd_soc_dapm_widget es8390_dapm_widgets[] = {
	/*Input Side*/
	SND_SOC_DAPM_INPUT("INPUT1"),
	SND_SOC_DAPM_INPUT("INPUT2"),
	SND_SOC_DAPM_INPUT("DMIC"),
	SND_SOC_DAPM_PGA("PGAL", SND_SOC_NOPM, 4, 0, NULL, 0),
	SND_SOC_DAPM_PGA("PGAR", SND_SOC_NOPM, 4, 0, NULL, 0),

	/*ADCs*/
	SND_SOC_DAPM_ADC("ADCL", NULL, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_ADC("ADCR", NULL, SND_SOC_NOPM, 0, 0),

	/* Audio Interface */
	SND_SOC_DAPM_AIF_OUT("I2S OUT", "I2S Capture", 0, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_AIF_IN("I2S IN", "I2S Playback", 0, SND_SOC_NOPM, 0, 0),

	/*DACs*/
	SND_SOC_DAPM_DAC("DACL", NULL, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_DAC("DACR", NULL, SND_SOC_NOPM, 0, 0),

	/*Output Side*/
	SND_SOC_DAPM_OUTPUT("HPOL"),
	SND_SOC_DAPM_OUTPUT("HPOR"),

	/* Digital Interface */
	SND_SOC_DAPM_PGA("IF DAC", SND_SOC_NOPM, 0, 0, NULL, 0),
	SND_SOC_DAPM_PGA("IF DACL1", SND_SOC_NOPM, 0, 0, NULL, 0),
	SND_SOC_DAPM_PGA("IF DACR1", SND_SOC_NOPM, 0, 0, NULL, 0),
	SND_SOC_DAPM_PGA("IF DACL2", SND_SOC_NOPM, 0, 0, NULL, 0),
	SND_SOC_DAPM_PGA("IF DACR2", SND_SOC_NOPM, 0, 0, NULL, 0),
	SND_SOC_DAPM_PGA("IF DACL3", SND_SOC_NOPM, 0, 0, NULL, 0),
	SND_SOC_DAPM_PGA("IF DACR3", SND_SOC_NOPM, 0, 0, NULL, 0),

	/* Digital Interface Select */
	SND_SOC_DAPM_MIXER("IF DACL Mixer", SND_SOC_NOPM, 0, 0,
			   &es8390_left_mixer_controls[0],
			   ARRAY_SIZE(es8390_left_mixer_controls)),
	SND_SOC_DAPM_MIXER("IF DACR Mixer", SND_SOC_NOPM, 0, 0,
			   &es8390_right_mixer_controls[0],
			   ARRAY_SIZE(es8390_right_mixer_controls)),

	SND_SOC_DAPM_MIXER("ADC Mixer", SND_SOC_NOPM, 0, 0,
			   &es8390_adc_mixer_controls[0],
			   ARRAY_SIZE(es8390_adc_mixer_controls)),
	SND_SOC_DAPM_MUX("ADC MUX", SND_SOC_NOPM, 0, 0, &es8390_dmic_mux_controls),

	SND_SOC_DAPM_MUX("OUTL MUX", SND_SOC_NOPM, 0, 0, &es8390_outl_mux_controls),
	SND_SOC_DAPM_MUX("OUTR MUX", SND_SOC_NOPM, 0, 0, &es8390_outr_mux_controls),
};


static const struct snd_soc_dapm_route es8390_dapm_routes[] = {
	{"PGAL", NULL, "INPUT1"},
	{"PGAR", NULL, "INPUT2"},

	{"ADCL", NULL, "PGAL"},
	{"ADCR", NULL, "PGAR"},

	{"ADC Mixer", "DACL ADCL Mixer", "DACL"},
	{"ADC Mixer", "DACR ADCR Mixer", "DACR"},
	{"ADC Mixer", NULL, "ADCL"},
	{"ADC Mixer", NULL, "ADCR"},

	{"ADC MUX", "AMIC", "ADC Mixer"},
	{"ADC MUX", "DMIC", "DMIC"},

	{"I2S OUT", NULL, "ADC MUX"},

	{"DACL", NULL, "I2S IN"},
	{"DACR", NULL, "I2S IN"},

	{"IF DACL1", NULL, "DACL"},
	{"IF DACR1", NULL, "DACR"},
	{"IF DACL2", NULL, "DACL"},
	{"IF DACR2", NULL, "DACR"},
	{"IF DACL3", NULL, "DACL"},
	{"IF DACR3", NULL, "DACR"},


	{"IF DACL Mixer", NULL, "IF DACL2"},
	{"IF DACL Mixer", "DACR DACL Mixer", "IF DACR1"},
	{"IF DACR Mixer", NULL, "IF DACR2"},
	{"IF DACR Mixer", "DACL DACR Mixer", "IF DACL1"},

	{"OUTL MUX", "normal", "IF DACL Mixer"},
	{"OUTL MUX", "DAC2 channel to DAC1 channel", "IF DACR Mixer"},
	{"OUTR MUX", "normal", "IF DACR Mixer"},
	{"OUTR MUX", "DAC1 channel to DAC2 channel", "IF DACL Mixer"},

	{"HPOL", NULL, "OUTL MUX"},
	{"HPOR", NULL, "OUTR MUX"},

};

struct _coeff_div {
	u16 fs;
	u32 mclk;
	u32 rate;
	u8 Reg0x04;
	u8 Reg0x05;
	u8 Reg0x06;
	u8 Reg0x07;
	u8 Reg0x08;
	u8 Reg0x09;
	u8 Reg0x0A;
	u8 Reg0x0F;
	u8 Reg0x11;
	u8 Reg0x21;
	u8 Reg0x22;
	u8 Reg0x26;
	u8 Reg0x30;
	u8 Reg0x41;
	u8 Reg0x42;
	u8 Reg0x43;
	u8 Reg0xF0;
	u8 Reg0xF1;
	u8 Reg0x16;
	u8 Reg0x18;
	u8 Reg0x19;
};


/* codec hifi mclk clock divider coefficients */
static const struct _coeff_div  coeff_div[] = {
	{32 ,256000 ,8000 ,0x00 ,0x57 ,0x84 ,0xD0 ,0x03 ,0xC1 ,0xB0 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{36 ,288000 ,8000 ,0x00 ,0x55 ,0x84 ,0xD0 ,0x01 ,0xC1 ,0x90 ,0x00 ,0x00 ,0x23 ,0x8F ,0xB7 ,0xC0 ,0x1F ,0x8F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{48 ,384000 ,8000 ,0x02 ,0x5F ,0x04 ,0xC0 ,0x03 ,0xC1 ,0xB0 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{64 ,512000 ,8000 ,0x00 ,0x4D ,0x24 ,0xC0 ,0x03 ,0xD1 ,0xB0 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{72 ,576000 ,8000 ,0x00 ,0x45 ,0x24 ,0xC0 ,0x01 ,0xD1 ,0x90 ,0x00 ,0x00 ,0x23 ,0x8F ,0xB7 ,0xC0 ,0x1F ,0x8F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{96 ,768000 ,8000 ,0x02 ,0x57 ,0x84 ,0xD0 ,0x03 ,0xC1 ,0xB0 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{128 ,1024000 ,8000 ,0x00 ,0x45 ,0x04 ,0xD0 ,0x03 ,0xC1 ,0xB0 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{192 ,1536000 ,8000 ,0x02 ,0x4D ,0x24 ,0xC0 ,0x03 ,0xD1 ,0xB0 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{256 ,2048000 ,8000 ,0x01 ,0x45 ,0x04 ,0xD0 ,0x03 ,0xC1 ,0xB0 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{288 ,2304000 ,8000 ,0x01 ,0x51 ,0x00 ,0xC0 ,0x01 ,0xC1 ,0x90 ,0x00 ,0x00 ,0x23 ,0x8F ,0xB7 ,0xC0 ,0x1F ,0x8F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{384 ,3072000 ,8000 ,0x02 ,0x45 ,0x04 ,0xD0 ,0x03 ,0xC1 ,0xB0 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{512 ,4096000 ,8000 ,0x00 ,0x41 ,0x04 ,0xE0 ,0x00 ,0xD1 ,0xB0 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{768 ,6144000 ,8000 ,0x05 ,0x45 ,0x04 ,0xD0 ,0x03 ,0xC1 ,0xB0 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{1024 ,8192000 ,8000 ,0x01 ,0x41 ,0x06 ,0xE0 ,0x00 ,0xD1 ,0xB0 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{1536 ,12288000 ,8000 ,0x02 ,0x41 ,0x04 ,0xE0 ,0x00 ,0xD1 ,0xB0 ,0x40 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{1625 ,13000000 ,8000 ,0x40 ,0x6E ,0x05 ,0xC8 ,0x01 ,0xC2 ,0x90 ,0x40 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0x63 ,0x95 ,0x00 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{2048 ,16384000 ,8000 ,0x03 ,0x44 ,0x01 ,0xC0 ,0x00 ,0xD2 ,0x80 ,0x40 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{2304 ,18432000 ,8000 ,0x11 ,0x45 ,0x25 ,0xF0 ,0x00 ,0xD1 ,0xB0 ,0x40 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{3072 ,24576000 ,8000 ,0x05 ,0x44 ,0x01 ,0xC0 ,0x00 ,0xD2 ,0x80 ,0x40 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{32 ,512000 ,16000 ,0x00 ,0x55 ,0x84 ,0xD0 ,0x01 ,0xC1 ,0x90 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{36 ,576000 ,16000 ,0x00 ,0x55 ,0x84 ,0xD0 ,0x01 ,0xC1 ,0x90 ,0x00 ,0x00 ,0x23 ,0x8F ,0xB7 ,0xC0 ,0x1F ,0x8F ,0x01 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{48 ,768000 ,16000 ,0x02 ,0x57 ,0x04 ,0xC0 ,0x01 ,0xC1 ,0x90 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{50 ,800000 ,16000 ,0x00 ,0x7E ,0x01 ,0xD9 ,0x00 ,0xC2 ,0x80 ,0x00 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0xC7 ,0x95 ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{64 ,1024000 ,16000 ,0x00 ,0x45 ,0x24 ,0xC0 ,0x01 ,0xD1 ,0x90 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{72 ,1152000 ,16000 ,0x00 ,0x45 ,0x24 ,0xC0 ,0x01 ,0xD1 ,0x90 ,0x00 ,0x00 ,0x23 ,0x8F ,0xB7 ,0xC0 ,0x1F ,0x8F ,0x01 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{96 ,1536000 ,16000 ,0x02 ,0x55 ,0x84 ,0xD0 ,0x01 ,0xC1 ,0x90 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{128 ,2048000 ,16000 ,0x00 ,0x51 ,0x04 ,0xD0 ,0x01 ,0xC1 ,0x90 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{144 ,2304000 ,16000 ,0x00 ,0x51 ,0x00 ,0xC0 ,0x01 ,0xC1 ,0x90 ,0x00 ,0x00 ,0x23 ,0x8F ,0xB7 ,0xC0 ,0x1F ,0x8F ,0x01 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{192 ,3072000 ,16000 ,0x02 ,0x65 ,0x25 ,0xE0 ,0x00 ,0xE1 ,0x90 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{256 ,4096000 ,16000 ,0x00 ,0x41 ,0x04 ,0xC0 ,0x01 ,0xD1 ,0x90 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{300 ,4800000 ,16000 ,0x02 ,0x66 ,0x01 ,0xD9 ,0x00 ,0xC2 ,0x80 ,0x00 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0xC7 ,0x95 ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{384 ,6144000 ,16000 ,0x02 ,0x51 ,0x04 ,0xD0 ,0x01 ,0xC1 ,0x90 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{512 ,8192000 ,16000 ,0x01 ,0x41 ,0x04 ,0xC0 ,0x01 ,0xD1 ,0x90 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{750 ,12000000 ,16000 ,0x0E ,0x7E ,0x01 ,0xC9 ,0x00 ,0xC2 ,0x80 ,0x40 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0xC7 ,0x95 ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{768 ,12288000 ,16000 ,0x02 ,0x41 ,0x04 ,0xC0 ,0x01 ,0xD1 ,0x90 ,0x40 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{1024 ,16384000 ,16000 ,0x03 ,0x41 ,0x04 ,0xC0 ,0x01 ,0xD1 ,0x90 ,0x40 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{1152 ,18432000 ,16000 ,0x08 ,0x51 ,0x04 ,0xD0 ,0x01 ,0xC1 ,0x90 ,0x40 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{1200 ,19200000 ,16000 ,0x0B ,0x66 ,0x01 ,0xD9 ,0x00 ,0xC2 ,0x80 ,0x40 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0xC7 ,0x95 ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{1500 ,24000000 ,16000 ,0x0E ,0x26 ,0x01 ,0xD9 ,0x00 ,0xC2 ,0x80 ,0xC0 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0xC7 ,0x95 ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{1536 ,24576000 ,16000 ,0x05 ,0x41 ,0x04 ,0xC0 ,0x01 ,0xD1 ,0x90 ,0xC0 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0xFF ,0x7F ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{1625 ,26000000 ,16000 ,0x40 ,0x6E ,0x05 ,0xC8 ,0x01 ,0xC2 ,0x90 ,0xC0 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0x63 ,0x95 ,0x00 ,0x12 ,0x00 ,0x12 ,0x31 ,0x0E},
	{800 ,19200000 ,24000 ,0x07 ,0x66 ,0x01 ,0xD9 ,0x00 ,0xC2 ,0x80 ,0x40 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0xC7 ,0x95 ,0x00 ,0x12 ,0x00 ,0x1A ,0x49 ,0x14},
	{600 ,19200000 ,32000 ,0x05 ,0x46 ,0x01 ,0xD8 ,0x10 ,0xD2 ,0x80 ,0x40 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0x63 ,0x95 ,0x00 ,0x12 ,0x00 ,0x23 ,0x61 ,0x1B},
	{32 ,1411200 ,44100 ,0x00 ,0x45 ,0xA4 ,0xD0 ,0x10 ,0xD1 ,0x80 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{64 ,2822400 ,44100 ,0x00 ,0x51 ,0x00 ,0xC0 ,0x10 ,0xC1 ,0x80 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{128 ,5644800 ,44100 ,0x00 ,0x41 ,0x04 ,0xD0 ,0x10 ,0xD1 ,0x80 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{256 ,11289600 ,44100 ,0x01 ,0x41 ,0x04 ,0xD0 ,0x10 ,0xD1 ,0x80 ,0x40 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{512 ,22579200 ,44100 ,0x03 ,0x41 ,0x04 ,0xD0 ,0x10 ,0xD1 ,0x80 ,0xC0 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{32 ,1536000 ,48000 ,0x00 ,0x45 ,0xA4 ,0xD0 ,0x10 ,0xD1 ,0x80 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{48 ,2304000 ,48000 ,0x02 ,0x55 ,0x04 ,0xC0 ,0x10 ,0xC1 ,0x80 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{50 ,2400000 ,48000 ,0x00 ,0x76 ,0x01 ,0xC8 ,0x10 ,0xC2 ,0x80 ,0x00 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0x63 ,0x95 ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{64 ,3072000 ,48000 ,0x00 ,0x51 ,0x04 ,0xC0 ,0x10 ,0xC1 ,0x80 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{100 ,4800000 ,48000 ,0x00 ,0x46 ,0x01 ,0xD8 ,0x10 ,0xD2 ,0x80 ,0x00 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0x63 ,0x95 ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{125 ,6000000 ,48000 ,0x04 ,0x6E ,0x05 ,0xC8 ,0x10 ,0xC2 ,0x80 ,0x00 ,0x01 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0x63 ,0x95 ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{128 ,6144000 ,48000 ,0x00 ,0x41 ,0x04 ,0xD0 ,0x10 ,0xD1 ,0x80 ,0x00 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{200 ,9600000 ,48000 ,0x01 ,0x46 ,0x01 ,0xD8 ,0x10 ,0xD2 ,0x80 ,0x00 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0x63 ,0x95 ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{250 ,12000000 ,48000 ,0x04 ,0x76 ,0x01 ,0xC8 ,0x10 ,0xC2 ,0x80 ,0x40 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0x63 ,0x95 ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{256 ,12288000 ,48000 ,0x01 ,0x41 ,0x04 ,0xD0 ,0x10 ,0xD1 ,0x80 ,0x40 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{384 ,18432000 ,48000 ,0x02 ,0x41 ,0x04 ,0xD0 ,0x10 ,0xD1 ,0x80 ,0x40 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{400 ,19200000 ,48000 ,0x03 ,0x46 ,0x01 ,0xD8 ,0x10 ,0xD2 ,0x80 ,0x40 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0x63 ,0x95 ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{500 ,24000000 ,48000 ,0x04 ,0x46 ,0x01 ,0xD8 ,0x10 ,0xD2 ,0x80 ,0xC0 ,0x00 ,0x18 ,0x95 ,0xD0 ,0xC0 ,0x63 ,0x95 ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{512 ,24576000 ,48000 ,0x03 ,0x41 ,0x04 ,0xD0 ,0x10 ,0xD1 ,0x80 ,0xC0 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{800 ,38400000 ,48000 ,0x18 ,0x45 ,0x04 ,0xC0 ,0x10 ,0xC1 ,0x80 ,0xC0 ,0x00 ,0x1F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x00 ,0x12 ,0x00 ,0x35 ,0x91 ,0x28},
	{128 ,11289600 ,88200 ,0x00 ,0x50 ,0x00 ,0xC0 ,0x10 ,0xC1 ,0x80 ,0x40 ,0x00 ,0x9F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x80 ,0x12 ,0xC0 ,0x32 ,0x89 ,0x25},
	{64 ,6144000 ,96000 ,0x00 ,0x41 ,0x00 ,0xD0 ,0x10 ,0xD1 ,0x80 ,0x00 ,0x00 ,0x9F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x80 ,0x12 ,0xC0 ,0x35 ,0x91 ,0x28},
	{128 ,12288000 ,96000 ,0x00 ,0x50 ,0x00 ,0xC0 ,0x10 ,0xC1 ,0x80 ,0xC0 ,0x00 ,0x9F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x80 ,0x12 ,0xC0 ,0x35 ,0x91 ,0x28},
	{256 ,24576000 ,96000 ,0x00 ,0x40 ,0x00 ,0xC0 ,0x10 ,0xC1 ,0x80 ,0xC0 ,0x00 ,0x9F ,0x7F ,0xBF ,0xC0 ,0x7F ,0x7F ,0x80 ,0x12 ,0xC0 ,0x35 ,0x91 ,0x28},
	{128 ,24576000 ,192000 ,0x00 ,0x50 ,0x00 ,0xC0 ,0x18 ,0xC1 ,0x81 ,0xC0 ,0x00 ,0x8F ,0x7F ,0xEF ,0xC0 ,0x3F ,0x7F ,0x80 ,0x12 ,0xC0 ,0x3F ,0xF9 ,0x3F},

	{50 ,400000 ,8000 ,0x00 ,0x75 ,0x05 ,0xC8 ,0x01 ,0xC1 ,0x90 ,0x10 ,0x00 ,0x18 ,0xC7 ,0xD0 ,0xC0 ,0x8F ,0xC7 ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{600 ,4800000 ,8000 ,0x05 ,0x65 ,0x25 ,0xF9 ,0x00 ,0xD1 ,0x90 ,0x10 ,0x00 ,0x18 ,0xC7 ,0xD0 ,0xC0 ,0x8F ,0xC7 ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{1500 ,12000000 ,8000 ,0x0E ,0x25 ,0x25 ,0xE8 ,0x00 ,0xD1 ,0x90 ,0x40 ,0x00 ,0x31 ,0xC7 ,0xC5 ,0x00 ,0x8F ,0xC7 ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{2400 ,19200000 ,8000 ,0x0B ,0x01 ,0x00 ,0xD0 ,0x00 ,0xD1 ,0x80 ,0x90 ,0x00 ,0x31 ,0xC7 ,0xC5 ,0x00 ,0xC7 ,0xC7 ,0x00 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{3000 ,24000000 ,8000 ,0x0E ,0x24 ,0x05 ,0xD0 ,0x00 ,0xC2 ,0x80 ,0xC0 ,0x00 ,0x31 ,0xC7 ,0xC5 ,0x00 ,0x8F ,0xC7 ,0x01 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},
	{3250 ,26000000 ,8000 ,0x40 ,0x05 ,0xA4 ,0xC0 ,0x00 ,0xD1 ,0x80 ,0xD0 ,0x00 ,0x31 ,0xC7 ,0xC5 ,0x00 ,0xC7 ,0xC7 ,0x00 ,0x12 ,0x00 ,0x09 ,0x19 ,0x07},

};
static inline int get_coeff(int mclk, int rate)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(coeff_div); i++) {
		if ( coeff_div[i].rate == rate &&  coeff_div[i].mclk == mclk)
			return i;
	}
	return -EINVAL;
}

/*
 * if PLL not be used, use internal clk1 for mclk,otherwise, use internal clk2 for PLL source.
 */
static int es8390_set_dai_sysclk(struct snd_soc_dai *dai,
			int clk_id, unsigned int freq, int dir)
{
	struct snd_soc_component *codec = dai->component;
	struct es8390_private *es8390 = snd_soc_component_get_drvdata(codec);

	printk("Enter into %s()\n", __func__);

	es8390->sysclk = freq;

	return 0;
}

static int es8390_set_dai_fmt(struct snd_soc_dai *codec_dai, unsigned int fmt)
{
	struct snd_soc_component *codec = codec_dai->component;
	struct es8390_private *es8390 = snd_soc_component_get_drvdata(codec);
	u8 state = 0;

	switch(fmt & SND_SOC_DAIFMT_MASTER_MASK)
	{
		case SND_SOC_DAIFMT_CBP_CFP:
			regmap_update_bits(es8390->regmap, ES8390_MASTER_MODE_REG01,
					ES8390_MASTER_MODE_EN, ES8390_MASTER_MODE_EN);
			break;
		case SND_SOC_DAIFMT_CBC_CFC:
			break;
		default:
			return -EINVAL;
	}

	switch(fmt & SND_SOC_DAIFMT_FORMAT_MASK)
	{
		case SND_SOC_DAIFMT_I2S:
			state |= ES8390_DAIFMT_I2S;
			break;
		case SND_SOC_DAIFMT_RIGHT_J:
			dev_err(codec->dev, "Codec driver does not support right justified\n");
			return -EINVAL;
		case SND_SOC_DAIFMT_LEFT_J:
			state |= ES8390_DAIFMT_LEFT_J;
			break;
		case SND_SOC_DAIFMT_DSP_A:
			state |= ES8390_DAIFMT_DSP_A;
			break;
		case SND_SOC_DAIFMT_DSP_B:
			state |= ES8390_DAIFMT_DSP_B;
			break;
		default:
			break;
	}
		regmap_update_bits(es8390->regmap, ES8390_ADC_REG20, ES8390_DAIFMT_MASK, state);
		regmap_update_bits(es8390->regmap, ES8390_DAC_REG40, ES8390_DAIFMT_MASK, state);

		/* clock inversion */
	switch (fmt & SND_SOC_DAIFMT_INV_MASK) {
		case SND_SOC_DAIFMT_NB_NF:
			break;
		case SND_SOC_DAIFMT_IB_IF:
			break;
		case SND_SOC_DAIFMT_IB_NF:
			break;
		case SND_SOC_DAIFMT_NB_IF:
			break;
		default:
			break;
		}

	return 0;
}

static int es8390_pcm_hw_params(struct snd_pcm_substream *substream,
			struct snd_pcm_hw_params *params,
			struct snd_soc_dai *dai)
{
	struct snd_soc_component *codec = dai->component;
	struct es8390_private *es8390 = snd_soc_component_get_drvdata(codec);
	int coeff;
	u8 state = 0;

	switch (params_format(params)){
		case SNDRV_PCM_FORMAT_S16_LE:
			state |= ES8390_S16_LE;
			break;
		case SNDRV_PCM_FORMAT_S20_3LE:
			state |= ES8390_S20_3_LE;
			break;
		case SNDRV_PCM_FORMAT_S18_3LE:
			state |= ES8390_S18_LE;
			break;
		case SNDRV_PCM_FORMAT_S24_LE:
			state |= ES8390_S24_LE;
			break;
		case SNDRV_PCM_FORMAT_S32_LE:
			state |= ES8390_S32_LE;
			break;
		default:
			return -EINVAL;
	}

	regmap_update_bits(es8390->regmap, ES8390_ADC_REG20, ES8390_DATA_LEN_MASK, state);
	regmap_update_bits(es8390->regmap, ES8390_DAC_REG40, ES8390_DATA_LEN_MASK, state);

	if(es8390->mclk_src == ES8390_SCLK_PIN)
	{
		regmap_update_bits(es8390->regmap, ES8390_MASTER_CLK_REG02,
					ES8390_MCLK_SOURCE, es8390->mclk_src);
		es8390->sysclk = params_channels(params) * params_width(params) * params_rate(params);
	}

	coeff = get_coeff(es8390->sysclk, params_rate(params));
	if(coeff >= 0)
	{
		regmap_write(es8390->regmap, ES8390_CLK_DIV1_REG04, coeff_div[coeff].Reg0x04);
		regmap_write(es8390->regmap, ES8390_CLK_MUL_REG05, coeff_div[coeff].Reg0x05);
		regmap_write(es8390->regmap, ES8390_CLK_MUX1_REG06, coeff_div[coeff].Reg0x06);
		regmap_write(es8390->regmap, ES8390_CLK_MUX2_REG07, coeff_div[coeff].Reg0x07);
		regmap_write(es8390->regmap, ES8390_CLK_CTL1_REG08, coeff_div[coeff].Reg0x08);
		regmap_write(es8390->regmap, ES8390_CLK_CTL2_REG09, coeff_div[coeff].Reg0x09);
		regmap_write(es8390->regmap, ES8390_CLK_CTL3_REG0A, coeff_div[coeff].Reg0x0A);
		regmap_update_bits(es8390->regmap, ES8390_OSC_CLK_REG0F,
						0xC0, coeff_div[coeff].Reg0x0F);
		regmap_write(es8390->regmap, ES8390_CLK_DIV2_REG11, coeff_div[coeff].Reg0x11);
		regmap_write(es8390->regmap, ES8390_ADC_REG21, coeff_div[coeff].Reg0x21);
		regmap_write(es8390->regmap, ES8390_ADC_REG22, coeff_div[coeff].Reg0x22);
		regmap_write(es8390->regmap, ES8390_OSR_VOL_REG26, coeff_div[coeff].Reg0x26);
		regmap_update_bits(es8390->regmap, ES8390_SYSTEM_REG30,
						0xC0, coeff_div[coeff].Reg0x30);
		regmap_write(es8390->regmap, ES8390_DAC_REG41, coeff_div[coeff].Reg0x41);
		regmap_write(es8390->regmap, ES8390_DAC_REG42, coeff_div[coeff].Reg0x42);
		regmap_update_bits(es8390->regmap, ES8390_DAC_REG43,
						0x81, coeff_div[coeff].Reg0x43);
		regmap_update_bits(es8390->regmap, ES8390_CHIP_MISC_REGF0,
						0x73, coeff_div[coeff].Reg0xF0);
		regmap_write(es8390->regmap, ES8390_CSM_STATE1_REGF1, coeff_div[coeff].Reg0xF1);
		regmap_write(es8390->regmap, ES8390_SYSTEM_REG16, coeff_div[coeff].Reg0x16);
		regmap_write(es8390->regmap, ES8390_SYSTEM_REG18, coeff_div[coeff].Reg0x18);
		regmap_write(es8390->regmap, ES8390_SYSTEM_REG19, coeff_div[coeff].Reg0x19);
	} else {
		dev_warn(codec->dev, "Clock coefficients do not match");
	}

	return 0;
}

static int es8390_set_bias_level(struct snd_soc_component *codec,
			enum snd_soc_bias_level level)
{
	int ret;
	struct es8390_private *es8390 = snd_soc_component_get_drvdata(codec);
	printk(KERN_ERR"Enter into %s(), level = %d\n", __func__, level);
	switch (level) {
	case SND_SOC_BIAS_ON:
		printk(KERN_ERR"%s on\n",__func__);
		ret = clk_prepare_enable(es8390->mclk);
		if (ret)
			return ret;
		regmap_write(es8390->regmap, ES8390_HPSW_REG69, 0x23);
		regmap_write(es8390->regmap, ES8390_ANA_CTL1_REG61, 0xD9);
		regmap_write(es8390->regmap, ES8390_ADC_EN_REG64, 0x8F);
		regmap_write(es8390->regmap, ES8390_CSM_JUMP_REG10, 0xE4);
		regmap_write(es8390->regmap, ES8390_RESET_REG00, 0x01);
		regmap_write(es8390->regmap, ES8390_CLK_OFF1_REG03, 0xC3);
		regmap_write(es8390->regmap, ES8390_ADC_HPF1_REG24, 0x6A);
		usleep_range(70000,72000);
		//usleep_range(45000,50000);
		regmap_write(es8390->regmap, ES8390_DAC_RESET_REG4D, 0X00);
		break;
	case SND_SOC_BIAS_PREPARE:
		printk("%s prepare\n",__func__);
		break;
	case SND_SOC_BIAS_STANDBY:
		printk(KERN_ERR"%s standby\n",__func__);
		regmap_write(es8390->regmap, ES8390_ADC_HPF1_REG24, 0x64);
		regmap_write(es8390->regmap, ES8390_CSM_JUMP_REG10, 0xD4);
		usleep_range(100000,120000);
		//usleep_range(70000,72000);
		regmap_write(es8390->regmap, ES8390_ANA_CTL1_REG61, 0x59);
		regmap_write(es8390->regmap, ES8390_ADC_EN_REG64, 0x8F);
		regmap_write(es8390->regmap, ES8390_CLK_OFF1_REG03, 0x00);
		regmap_write(es8390->regmap, ES8390_RESET_REG00, 0x3E);
		break;
	case SND_SOC_BIAS_OFF:
		printk("%s off\n",__func__);
#if 0
		if (!es8390->adc_slot)
			clk_disable_unprepare(es8390->mclk);
#endif
		break;
	}
	regmap_write(es8390->regmap, ES8390_ADC_EN_REG64, 0x8F);

	return 0;
}



static int es8390_mute(struct snd_soc_dai *dai, int mute, int direction)
{
	struct snd_soc_component *codec = dai->component;
	struct es8390_private *es8390 = snd_soc_component_get_drvdata(codec);
	printk("Enter into %s(), mute = %d\n", __func__, mute);

	if(mute) {
		if (direction == SNDRV_PCM_STREAM_PLAYBACK) {
			regmap_update_bits(es8390->regmap, ES8390_DAC_REG40,
						0x03, 0x03);
		} else {
			regmap_update_bits(es8390->regmap, ES8390_ADC_REG20,
						0x03, 0x03);
		}
	} else {
		queue_delayed_work(system_wq, &es8390->state_work,
				   msecs_to_jiffies(15));
		if (direction == SNDRV_PCM_STREAM_PLAYBACK) {
			regmap_update_bits(es8390->regmap, ES8390_DAC_REG40,
						0x03, 0x00);

		} else {
			regmap_update_bits(es8390->regmap, ES8390_ADC_REG20,
						0x03, 0x00);
		}
	}

	return 0;
}

#define es8390_RATES SNDRV_PCM_RATE_8000_96000

#define es8390_FORMATS (SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S20_3LE |\
		SNDRV_PCM_FMTBIT_S24_LE | SNDRV_PCM_FMTBIT_S24_3LE | SNDRV_PCM_FMTBIT_S32_LE)

static const struct snd_soc_dai_ops es8390_ops = {
	.hw_params = es8390_pcm_hw_params,
	.set_fmt = es8390_set_dai_fmt,
	.set_sysclk = es8390_set_dai_sysclk,
	.mute_stream = es8390_mute,
};

static struct snd_soc_dai_driver es8390_dai = {
	.name = "ES8390 HiFi",
	.playback = {
		.stream_name = "Playback",
		.channels_min = 1,
		.channels_max = 2,
		.rates = es8390_RATES,
		.formats = es8390_FORMATS,
	},
	.capture = {
		.stream_name = "Capture",
		.channels_min = 1,
		.channels_max = 2,
		.rates = es8390_RATES,
		.formats = es8390_FORMATS,
	},
	.ops = &es8390_ops,
	.symmetric_rate = 1,
};


static void es8390_state_delay_work(struct work_struct *work)
{
	struct es8390_private *es8390 =
		container_of(work, struct es8390_private, state_work.work);
	unsigned int state;

	mutex_lock(&es8390->lock);
	regmap_read(es8390->regmap, ES8390_CSM_STATE1_REGF1, &state);
	state &= 0x1F;
	if (state != ES8390_STATE_ON) {
		printk("Enter into %s__state fail()\n", __func__);
		regmap_write(es8390->regmap, ES8390_HPSW_REG69, 0x23);
		regmap_write(es8390->regmap, ES8390_ANA_CTL1_REG61, 0xF9);
		regmap_write(es8390->regmap, ES8390_ADC_EN_REG64, 0x8F);
		regmap_write(es8390->regmap, ES8390_CSM_JUMP_REG10, 0xE4);
		regmap_write(es8390->regmap, ES8390_RESET_REG00, 0x01);
		regmap_write(es8390->regmap, ES8390_CLK_OFF1_REG03, 0xC3);
		//usleep_range(45000,50000);
		regmap_write(es8390->regmap, ES8390_DAC_RESET_REG4D, 0X00);
	}
	mutex_unlock(&es8390->lock);
}

static void es8390_init(struct snd_soc_component *codec)
{
	struct es8390_private *es8390 = snd_soc_component_get_drvdata(codec);

	regmap_write(es8390->regmap, ES8390_ISO_CTL_REGF3, 0x00);
	regmap_write(es8390->regmap, ES8390_RESET_REG00, 0x7E);
	regmap_write(es8390->regmap, ES8390_ISO_CTL_REGF3, 0x38);
	regmap_write(es8390->regmap, ES8390_ADC_HPF1_REG24, 0x64);
	if(es8390->adcinv == true)
		regmap_write(es8390->regmap, ES8390_ADC_HPF2_REG25, 0x64);
	else
		regmap_write(es8390->regmap, ES8390_ADC_HPF2_REG25, 0x04);

	if(es8390->dacinv == true)
		regmap_write(es8390->regmap, ES8390_DAC_INV_REG45, 0x63);
	else
		regmap_write(es8390->regmap, ES8390_DAC_INV_REG45, 0x03);


	regmap_write(es8390->regmap, ES8390_VMID_REG60, 0x2A);
	regmap_write(es8390->regmap, ES8390_ANA_CTL1_REG61, 0xC9);
	regmap_write(es8390->regmap, ES8390_ANA_VSEL_REG62, 0x4F);
	regmap_write(es8390->regmap, ES8390_ANA_CTL2_REG63, 0x06);
	regmap_write(es8390->regmap, ES8390_LOW_POWER1_REG6B, 0x00);
	regmap_write(es8390->regmap, ES8390_DMIC_EN_REG6D, 0x28);

	regmap_write(es8390->regmap, ES8390_PGA_SW_REG6E, 0xAA);
	regmap_write(es8390->regmap, ES8390_MOD_SW1_REG6F, 0x66);
	regmap_write(es8390->regmap, ES8390_MOD_SW2_REG70, 0x99);
	regmap_write(es8390->regmap, ES8390_ADC_MODE_REG23, (0x00 | ES8390_TDM_MODE));

	if(es8390->dmic == true) {
		regmap_update_bits(es8390->regmap, ES8390_DMIC_EN_REG6D, 0xC0, 0xC0);
		regmap_update_bits(es8390->regmap, ES8390_ADC_MODE_REG23, 0x03, 0x03);
	} else {
		regmap_update_bits(es8390->regmap, ES8390_DMIC_EN_REG6D, 0xC0, 0x00);
		regmap_update_bits(es8390->regmap, ES8390_ADC_MODE_REG23, 0x03, 0x00);
	}

	regmap_write(es8390->regmap, ES8390_ADC_MODE_REG23, 0x20);

	regmap_write(es8390->regmap, ES8390_MIC1_GAIN_REG72, 0x10);
	regmap_write(es8390->regmap, ES8390_MIC2_GAIN_REG73, 0x10);
	regmap_write(es8390->regmap, ES8390_CSM_JUMP_REG10, 0xC4);
	regmap_write(es8390->regmap, ES8390_MASTER_MODE_REG01, 0x08);
	regmap_write(es8390->regmap, ES8390_CSM_STATE1_REGF1, 0x00);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG12, 0x01);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG13, 0x01);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG14, 0x01);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG15, 0x01);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG16, 0x35);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG17, 0x09);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG18, 0x91);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG19, 0x28);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG1A, 0x01);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG1B, 0x01);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG1C, 0x11);

	regmap_write(es8390->regmap, ES8390_CHIP_MISC_REGF0, 0x12);
	regmap_write(es8390->regmap, ES8390_MASTER_CLK_REG02, 0x00);
	regmap_write(es8390->regmap, ES8390_CLK_DIV1_REG04, 0x00);
	regmap_write(es8390->regmap, ES8390_CLK_MUL_REG05, 0x10);
	regmap_write(es8390->regmap, ES8390_CLK_MUX1_REG06, 0x00);
	regmap_write(es8390->regmap, ES8390_CLK_MUX2_REG07, 0xC0);
	regmap_write(es8390->regmap, ES8390_CLK_CTL1_REG08, 0x00);
	regmap_write(es8390->regmap, ES8390_CLK_CTL2_REG09, 0xC0);
	regmap_write(es8390->regmap, ES8390_CLK_CTL3_REG0A, 0x80);
	regmap_write(es8390->regmap, ES8390_SCLK_DIV_REG0B, 0x04);
	regmap_write(es8390->regmap, ES8390_LRCK_DIV1_REG0C, 0x01);
	regmap_write(es8390->regmap, ES8390_LRCK_DIV2_REG0D, 0x00);
	regmap_write(es8390->regmap, ES8390_OSC_CLK_REG0F, 0x00);
	regmap_write(es8390->regmap, ES8390_ADC_REG21, 0x1F);
	regmap_write(es8390->regmap, ES8390_ADC_REG22, 0x7F);
	regmap_write(es8390->regmap, ES8390_ADC_MUTE_REG2F, 0xC0);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG30, 0xF4);
	regmap_write(es8390->regmap, ES8390_DAC_REG41, 0x7F);
	regmap_write(es8390->regmap, ES8390_DAC_REG42, 0x7F);
	regmap_write(es8390->regmap, ES8390_DAC_REG43, 0x10);
	regmap_write(es8390->regmap, ES8390_DAC_RAMP_REG49, 0x0F);
	regmap_write(es8390->regmap, ES8390_SYSTEM_REG4C, 0xC0);
	regmap_write(es8390->regmap, ES8390_RESET_REG00, 0x00);
	regmap_write(es8390->regmap, ES8390_CLK_OFF1_REG03, 0xC1);
	regmap_write(es8390->regmap, ES8390_RESET_REG00, 0x01);
	regmap_write(es8390->regmap, ES8390_DAC_RESET_REG4D, 0x02);

	regmap_update_bits(es8390->regmap, ES8390_PTDM_SLOT_REG2A,
					ES8390_TDM_SLOT, (es8390->adc_slot << 4));
	regmap_update_bits(es8390->regmap, ES8390_DAC_RAMP_REG49,
					ES8390_TDM_SLOT, (es8390->dac_slot << 4));

	regmap_update_bits(es8390->regmap, ES8390_ADC_REG20, 0x03, 0x03);
	regmap_update_bits(es8390->regmap, ES8390_DAC_REG40, 0x03, 0x03);

	//es8390_set_bias_level(codec, SND_SOC_BIAS_STANDBY);
}

static int es8390_suspend(struct snd_soc_component *codec)
{
	struct es8390_private *es8390 = snd_soc_component_get_drvdata(codec);
	printk("Enter into %s()\n", __func__);

	es8390_set_bias_level(codec, SND_SOC_BIAS_STANDBY);
	regcache_cache_only(es8390->regmap, true);
	regcache_mark_dirty(es8390->regmap);

	return 0;
}

static int es8390_resume(struct snd_soc_component *codec)
{
	struct es8390_private *es8390 = snd_soc_component_get_drvdata(codec);
	unsigned int regv;
	printk("Enter into %s()\n", __func__);

	regcache_cache_only(es8390->regmap, false);
	regcache_cache_bypass(es8390->regmap, true);
	regmap_read(es8390->regmap, ES8390_RESET_REG00, &regv);
	regcache_cache_bypass(es8390->regmap, false);

	if(regv == 0xff)
		es8390_init(codec);
	else
		es8390_set_bias_level(codec, SND_SOC_BIAS_ON);

	regcache_sync(es8390->regmap);

	return 0;
}

static int es8390_probe(struct snd_soc_component *codec)
{
	int ret = 0;
	struct es8390_private *es8390 = snd_soc_component_get_drvdata(codec);
	printk("Enter into %s()\n", __func__);

	ret = device_property_read_u8(codec->dev, "everest,mclk-src", &es8390->mclk_src);
	if (ret != 0) {
		dev_dbg(codec->dev, "mclk-src return %d", ret);
		es8390->mclk_src = ES8390_MCLK_SOURCE;
	}

	ret = device_property_read_u8(codec->dev, "everest,adc-slot", &es8390->adc_slot);
	if (ret != 0) {
		dev_dbg(codec->dev, "adc-slot return %d", ret);
		es8390->adc_slot = 0x00;
	}

	ret = device_property_read_u8(codec->dev, "everest,dac-slot", &es8390->dac_slot);
	if (ret != 0) {
		dev_dbg(codec->dev, "dac-slot return %d", ret);
		es8390->dac_slot = 0x00;
	}

	es8390->adcinv = device_property_read_bool(codec->dev,
			"everest,adc-inverted");
	dev_dbg(codec->dev, "adc-inverted %x", es8390->adcinv);

	es8390->dacinv = device_property_read_bool(codec->dev,
			"everest,dac-inverted");
	dev_dbg(codec->dev, "dac-inverted %x", es8390->dacinv);

	es8390->dmic = device_property_read_bool(codec->dev,
			"everest,dmic-enabled");
	dev_dbg(codec->dev, "dmic-enabled %x", es8390->dmic);

	if (!es8390->adc_slot) {
		es8390->mclk = devm_clk_get(codec->dev, "mclk");
		if (IS_ERR(es8390->mclk)) {
			dev_err(codec->dev, "%s,unable to get mclk\n", __func__);
			return PTR_ERR(es8390->mclk);
		}
		if (!es8390->mclk)
			dev_err(codec->dev, "%s, assuming static mclk\n", __func__);

		ret = clk_prepare_enable(es8390->mclk);
		if (ret) {
			dev_err(codec->dev, "%s, unable to enable mclk\n", __func__);
			return ret;
		}
	}

	es8390_init(codec);

	return 0;
}

static void es8390_remove(struct snd_soc_component *codec)
{
	struct es8390_private *es8390 = snd_soc_component_get_drvdata(codec);

	cancel_delayed_work_sync(&es8390->state_work);

	printk("Enter into %s()\n", __func__);
	regmap_write(es8390->regmap, ES8390_MASTER_MODE_REG01, 0x28);
	regmap_write(es8390->regmap, ES8390_HPSW_REG69, 0x00);
	regmap_write(es8390->regmap, ES8390_VMID_REG60, 0x00);
	regmap_write(es8390->regmap, ES8390_RESET_REG00, 0x00);
	regmap_write(es8390->regmap, ES8390_CSM_JUMP_REG10, 0xCC);
	usleep_range(500000,550000); //500MS
	regmap_write(es8390->regmap, ES8390_CSM_JUMP_REG10, 0x00);
	regmap_write(es8390->regmap, ES8390_ANA_CTL1_REG61, 0x08);
	regmap_write(es8390->regmap, ES8390_ISO_CTL_REGF3, 0xC1);
	regmap_write(es8390->regmap, ES8390_PULL_DOWN_REGF2, 0x00);

}

static struct snd_soc_component_driver soc_codec_dev_es8390 = {
	.probe = es8390_probe,
	.remove = es8390_remove,
	.suspend = es8390_suspend,
	.resume = es8390_resume,
	.set_bias_level = es8390_set_bias_level,
	//.idle_bias_off = 0,

	.controls = es8390_snd_controls,
	.num_controls = ARRAY_SIZE(es8390_snd_controls),
	.dapm_widgets = es8390_dapm_widgets,
	.num_dapm_widgets = ARRAY_SIZE(es8390_dapm_widgets),
	.dapm_routes = es8390_dapm_routes,
	.num_dapm_routes = ARRAY_SIZE(es8390_dapm_routes),
};

static struct regmap_config es8390_regmap = {
	.reg_bits = 8,
	.val_bits = 8,

	.max_register = ES8390_MAX_REGISTER,

	.volatile_reg = es8390_volatile_register,
	.cache_type = REGCACHE_RBTREE,
};

#ifdef CONFIG_OF
static struct of_device_id es8390_if_dt_ids[] = {
	{ .compatible = "everest,es8390", },
	{ }
};
MODULE_DEVICE_TABLE(of, es8390_if_dt_ids);
#endif

static void es8390_i2c_shutdown(struct i2c_client *i2c)
{
	struct es8390_private *es8390;

	es8390 = i2c_get_clientdata(i2c);
	dev_dbg(&i2c->dev, "Enter into %s\n", __func__);

	cancel_delayed_work_sync(&es8390->state_work);

	regmap_write(es8390->regmap, ES8390_MASTER_MODE_REG01, 0x28);
	regmap_write(es8390->regmap, ES8390_HPSW_REG69, 0x00);
	regmap_write(es8390->regmap, ES8390_VMID_REG60, 0x00);
	regmap_write(es8390->regmap, ES8390_RESET_REG00, 0x00);
	regmap_write(es8390->regmap, ES8390_CSM_JUMP_REG10, 0xCC);
	usleep_range(500000,550000); //500MS
	regmap_write(es8390->regmap, ES8390_CSM_JUMP_REG10, 0x00);
	regmap_write(es8390->regmap, ES8390_ANA_CTL1_REG61, 0x08);
	regmap_write(es8390->regmap, ES8390_ISO_CTL_REGF3, 0xC1);
	regmap_write(es8390->regmap, ES8390_PULL_DOWN_REGF2, 0x00);
}

static int es8390_i2c_probe(struct i2c_client *i2c_client)
{
	struct es8390_private *es8390;
	int ret = -1;
	//unsigned int val;

	printk("Enter into %s\n", __func__);
	es8390 = devm_kzalloc(&i2c_client->dev,
			sizeof(*es8390), GFP_KERNEL);
	if (es8390 == NULL)
		return -ENOMEM;

	mutex_init(&es8390->lock);
	INIT_DELAYED_WORK(&es8390->state_work,
			  es8390_state_delay_work);

	i2c_set_clientdata(i2c_client, es8390);
	es8390->regmap = devm_regmap_init_i2c(i2c_client, &es8390_regmap);
	if (IS_ERR(es8390->regmap)) {
		ret = PTR_ERR(es8390->regmap);
		dev_err(&i2c_client->dev, "regmap_init() failed: %d\n", ret);
		return ret;
	}

	ret =  devm_snd_soc_register_component(&i2c_client->dev,
			&soc_codec_dev_es8390,
			&es8390_dai,
			1);
	if (ret < 0) {
		return ret;
	}

	printk("Exit %s\n", __func__);
	return ret;
}

static const struct i2c_device_id es8390_i2c_id[] = {
	{"es8390", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, es8390_i2c_id);

static struct i2c_driver es8390_i2c_driver = {
	.driver = {
		.name	= "es8390",
		.owner	= THIS_MODULE,
		.of_match_table = of_match_ptr(es8390_if_dt_ids),
	},
	.shutdown = es8390_i2c_shutdown,
	.probe = es8390_i2c_probe,
	.id_table = es8390_i2c_id,
};
module_i2c_driver(es8390_i2c_driver);

MODULE_DESCRIPTION("ASoC es8390 driver");
MODULE_AUTHOR("Michael Zhang <zhangyi@everest-semi.com>");
MODULE_LICENSE("GPL");
