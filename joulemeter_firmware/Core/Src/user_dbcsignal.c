/*
 * user_dbcsignal.c
 */

#include <string.h>
#include <strings.h>
#include "user_dbcsignal.h"

#define ATTRIBUTE	"JoulemeterValue"
#define SPEED_VALUE	"VehicleSpeed"

static bool Is_Space(char c) {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool Is_Digit(char c) {
	return c >= '0' && c <= '9';
}

static void Skip_Spaces(const char **p) {
	while (Is_Space(**p)) (*p)++;
}

static bool Take_Char(const char **p, char c) {
	Skip_Spaces(p);
	if (**p != c) return false;
	(*p)++;
	return true;
}

// False if the word does not fit, because then it could match another long one.
static bool Take_Word(const char **p, char word[DBCSIGNAL_NAME_LEN]) {
	Skip_Spaces(p);
	uint32_t len = 0;
	while (**p != '\0' && !Is_Space(**p) && strchr(":;,\"()[]|@", **p) == NULL) {
		if (len + 1U >= DBCSIGNAL_NAME_LEN) return false;
		word[len++] = *(*p)++;
	}
	word[len] = '\0';
	return len > 0U;
}

static bool Take_Keyword(const char **p, const char *keyword) {
	const char *start = *p;
	char word[DBCSIGNAL_NAME_LEN];
	if (Take_Word(p, word) && strcmp(word, keyword) == 0) return true;
	*p = start;
	return false;
}

static bool Take_String(const char **p, char text[DBCSIGNAL_NAME_LEN]) {
	if (!Take_Char(p, '"')) return false;
	uint32_t len = 0;
	while (**p != '"') {
		if (**p == '\0') return false;
		if (len + 1U < DBCSIGNAL_NAME_LEN) text[len++] = **p;
		(*p)++;
	}
	(*p)++;
	text[len] = '\0';
	return true;
}

static bool Take_Unsigned(const char **p, uint32_t *value) {
	Skip_Spaces(p);
	if (!Is_Digit(**p)) return false;
	uint64_t v = 0;
	while (Is_Digit(**p)) {
		v = v * 10U + (uint32_t)(*(*p)++ - '0');
		if (v > UINT32_MAX) return false;
	}
	*value = (uint32_t)v;
	return true;
}

// Not strtof: newlib's version allocates memory.
static bool Take_Float(const char **p, float *value) {
	Skip_Spaces(p);
	bool negative = **p == '-';
	if (**p == '-' || **p == '+') (*p)++;

	uint32_t mantissa = 0;
	int32_t exponent = 0;
	bool any_digit = false, after_point = false;
	for (; Is_Digit(**p) || (**p == '.' && !after_point); (*p)++) {
		if (**p == '.') {
			after_point = true;
			continue;
		}
		any_digit = true;
		if (mantissa < 100000000U) {
			mantissa = mantissa * 10U + (uint32_t)(**p - '0');
			if (after_point) exponent--;
		} else if (!after_point) {
			exponent++;
		}
	}
	if (!any_digit) return false;

	if (**p == 'e' || **p == 'E') {
		(*p)++;
		bool exponent_negative = **p == '-';
		if (**p == '-' || **p == '+') (*p)++;
		uint32_t e;
		if (!Take_Unsigned(p, &e) || e > 60U) return false;
		exponent += exponent_negative ? -(int32_t)e : (int32_t)e;
	}
	float scale = 1.0F;
	for (int32_t i = exponent < 0 ? -exponent : exponent; i > 0; i--) scale *= 10.0F;
	float result = exponent < 0 ? (float)mantissa / scale : (float)mantissa * scale;
	*value = negative ? -result : result;
	return true;
}

static bool Unit_To_Metres_Per_Second(const char *unit, float *scale) {
	static const struct {
		const char *unit;
		float scale;
	} units[] = {
		{ "km/h", 1.0F / 3.6F }, { "kmh", 1.0F / 3.6F }, { "kph", 1.0F / 3.6F }, { "m/s", 1.0F }, { "mph", 0.44704F },
	};
	for (uint32_t i = 0; i < sizeof units / sizeof units[0]; i++) {
		if (strcasecmp(unit, units[i].unit) == 0) {
			*scale = units[i].scale;
			return true;
		}
	}
	return false;
}

static uint8_t Next_Bit(const DbcSignal *signal, uint8_t bit) {
	if (!signal->big_endian) return bit + 1U;
	return bit % 8U == 0U ? bit + 15U : bit - 1U;
}

static bool Fits_In_Frame(const DbcSignal *signal) {
	uint8_t bit = signal->start_bit;
	for (uint8_t i = 0; i < signal->length; i++) {
		if (bit >= 64U) return false;
		bit = Next_Bit(signal, bit);
	}
	return true;
}

// BA_DEF_ SG_ "JoulemeterValue" ENUM "None","VehicleSpeed";
static void Read_Attribute_Definition(DbcSignal_Finder *finder, const char *p) {
	char text[DBCSIGNAL_NAME_LEN];
	if (!Take_Keyword(&p, "SG_") || !Take_String(&p, text) || strcmp(text, ATTRIBUTE) != 0 || !Take_Keyword(&p, "ENUM")) return;
	for (int32_t index = 0; Take_String(&p, text); index++) {
		if (strcmp(text, SPEED_VALUE) == 0) finder->speed_enum_index = index;
		if (!Take_Char(&p, ',')) return;
	}
}

// BA_ "JoulemeterValue" SG_ 512 WheelSpeed 1;    The value can also be the enum's text.
static void Read_Attribute(DbcSignal_Finder *finder, const char *p) {
	char text[DBCSIGNAL_NAME_LEN], name[DBCSIGNAL_NAME_LEN];
	uint32_t id, index;
	if (!Take_String(&p, text) || strcmp(text, ATTRIBUTE) != 0 || !Take_Keyword(&p, "SG_")) return;
	if (!Take_Unsigned(&p, &id) || !Take_Word(&p, name)) return;
	bool is_speed = Take_String(&p, text) ? strcmp(text, SPEED_VALUE) == 0
		: Take_Unsigned(&p, &index) && finder->speed_enum_index >= 0 && index == (uint32_t)finder->speed_enum_index;
	if (!is_speed) return;
	finder->marked_count++;
	finder->marked_id = id;
	strcpy(finder->marked_name, name);
}

// SG_ WheelSpeed : 7|16@0+ (0.01,0) [0|300] "km/h" Panel
static void Read_Signal(DbcSignal_Finder *finder, const char *p) {
	char text[DBCSIGNAL_NAME_LEN];
	if (!Take_Word(&p, text) || strcmp(text, finder->marked_name) != 0) return;
	finder->defined = true;
	finder->unsupported = true;		// Until everything was read

	DbcSignal *signal = &finder->signal;
	uint32_t start, length, order;
	float limit, scale;
	if (!Take_Char(&p, ':')) return;		// Multiplexed signals have an extra word here
	if (!Take_Unsigned(&p, &start) || !Take_Char(&p, '|') || !Take_Unsigned(&p, &length)) return;
	if (!Take_Char(&p, '@') || !Take_Unsigned(&p, &order) || order > 1U) return;
	bool is_signed = Take_Char(&p, '-');
	if (!is_signed && !Take_Char(&p, '+')) return;
	if (!Take_Char(&p, '(') || !Take_Float(&p, &signal->factor) || !Take_Char(&p, ',') || !Take_Float(&p, &signal->offset) || !Take_Char(&p, ')')) return;
	if (!Take_Char(&p, '[') || !Take_Float(&p, &limit) || !Take_Char(&p, '|') || !Take_Float(&p, &limit) || !Take_Char(&p, ']')) return;
	if (!Take_String(&p, text) || !Unit_To_Metres_Per_Second(text, &scale)) return;
	if (start >= 64U || length == 0U || length > 32U) return;

	signal->id = finder->marked_id;
	signal->start_bit = (uint8_t)start;
	signal->length = (uint8_t)length;
	signal->big_endian = order == 0U;
	signal->is_signed = is_signed;
	signal->is_float = false;
	signal->factor *= scale;
	signal->offset *= scale;
	finder->unsupported = !Fits_In_Frame(signal);
}

// SIG_VALTYPE_ 512 WheelSpeed : 1;    1 is a 32-bit float, 2 a 64-bit one
static void Read_Value_Type(DbcSignal_Finder *finder, const char *p) {
	char name[DBCSIGNAL_NAME_LEN];
	uint32_t id, type;
	if (!Take_Unsigned(&p, &id) || id != finder->marked_id || !Take_Word(&p, name) || strcmp(name, finder->marked_name) != 0) return;
	Take_Char(&p, ':');
	if (!Take_Unsigned(&p, &type) || type == 0U) return;
	if (type == 1U && finder->signal.length == 32U) finder->signal.is_float = true;
	else finder->unsupported = true;
}

static void Read_Line(DbcSignal_Finder *finder) {
	const char *p = finder->line;
	char keyword[DBCSIGNAL_NAME_LEN];
	if (!Take_Word(&p, keyword)) return;
	if (!finder->second_pass) {
		if (strcmp(keyword, "BA_DEF_") == 0) Read_Attribute_Definition(finder, p);
		else if (strcmp(keyword, "BA_") == 0) Read_Attribute(finder, p);
		return;
	}
	if (strcmp(keyword, "BO_") == 0) {
		uint32_t id;
		finder->in_marked_message = Take_Unsigned(&p, &id) && id == finder->marked_id;
	} else if (strcmp(keyword, "SG_") == 0) {
		if (finder->in_marked_message) Read_Signal(finder, p);
	} else if (strcmp(keyword, "SIG_VALTYPE_") == 0) {
		Read_Value_Type(finder, p);
	}
}

static void End_Line(DbcSignal_Finder *finder) {
	finder->line[finder->line_fill] = '\0';
	Read_Line(finder);
	finder->line_fill = 0;
}

static void Reset_Text(DbcSignal_Finder *finder) {
	finder->in_string = false;
	finder->escaped = false;
	finder->line_fill = 0;
}

void DbcSignal_Begin(DbcSignal_Finder *finder) {
	memset(finder, 0, sizeof *finder);
	finder->speed_enum_index = -1;
}

// Comments can have line breaks in their text, and a line of it could look like a definition.
// The end of a line that is too long is dropped: only comments and lists of values get that long.
void DbcSignal_Feed(DbcSignal_Finder *finder, const uint8_t *data, uint16_t len) {
	for (uint16_t i = 0; i < len; i++) {
		char c = (char)data[i];
		if (c == '\n' && !finder->in_string) {
			End_Line(finder);
			continue;
		}
		if (c == '"' && !finder->escaped) finder->in_string = !finder->in_string;
		finder->escaped = finder->in_string && c == '\\' && !finder->escaped;
		if (finder->line_fill < DBCSIGNAL_LINE_LEN - 1U && c != '\0') finder->line[finder->line_fill++] = c;
	}
}

bool DbcSignal_BeginSecondPass(DbcSignal_Finder *finder) {
	End_Line(finder);
	Reset_Text(finder);
	finder->second_pass = true;
	return finder->marked_count == 1U;
}

DbcSignal_Result DbcSignal_Finish(DbcSignal_Finder *finder, DbcSignal *signal) {
	End_Line(finder);
	if (finder->marked_count == 0U) return DBCSIGNAL_NOT_MARKED;
	if (finder->marked_count > 1U || !finder->defined || finder->unsupported) return DBCSIGNAL_UNSUPPORTED;
	*signal = finder->signal;
	return DBCSIGNAL_FOUND;
}

bool DbcSignal_Decode(const DbcSignal *signal, uint32_t id, uint8_t dlc, const uint8_t *data, float *value) {
	if (id != signal->id) return false;

	uint32_t raw = 0;
	uint8_t bit = signal->start_bit;
	for (uint8_t i = 0; i < signal->length; i++) {
		if (bit / 8U >= dlc) return false;
		uint32_t b = (data[bit / 8U] >> (bit % 8U)) & 1U;
		if (signal->big_endian) raw = (raw << 1) | b;
		else raw |= b << i;
		bit = Next_Bit(signal, bit);
	}

	float number;
	if (signal->is_float) {
		memcpy(&number, &raw, sizeof number);
	} else if (signal->is_signed) {
		uint32_t sign = 1UL << (signal->length - 1U);
		number = (float)(int32_t)((raw ^ sign) - sign);
	} else {
		number = (float)raw;
	}
	*value = number * signal->factor + signal->offset;
	return true;
}
