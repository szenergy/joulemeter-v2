// Finds the speed signal in DBC files and decodes it.

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "user_dbcsignal.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

#define DEF "BA_DEF_ SG_  \"JoulemeterValue\" ENUM  \"None\",\"VehicleSpeed\";\n"
#define MARK DEF "BA_ \"JoulemeterValue\" SG_ 291 Speed 1;\n"

static DbcSignal found;

static DbcSignal_Result Find_In(const char *text, size_t size, size_t piece) {
	static DbcSignal_Finder finder;
	DbcSignal_Begin(&finder);
	do {
		for (size_t pos = 0; pos < size; pos += piece) {
			size_t left = size - pos;
			DbcSignal_Feed(&finder, (const uint8_t *)text + pos, (uint16_t)(left < piece ? left : piece));
		}
	} while (!finder.second_pass && DbcSignal_BeginSecondPass(&finder));
	return DbcSignal_Finish(&finder, &found);
}

static DbcSignal_Result Find(const char *text) {
	return Find_In(text, strlen(text), 512);
}

static bool Decodes_To(uint32_t id, uint8_t dlc, const uint8_t *data, float expected) {
	float value;
	if (!DbcSignal_Decode(&found, id, dlc, data, &value)) return false;
	if (fabsf(value - expected) <= 1e-5F * (1.0F + fabsf(expected))) return true;
	printf("  decoded %f, expected %f\n", value, expected);
	return false;
}

static void Test_Car_Dbc() {
	static char text[100000];
	FILE *f = fopen("samples/SZElectron_2027.dbc", "rb");
	CHECK(f != NULL);
	if (f == NULL) return;
	size_t size = fread(text, 1, sizeof text, f);
	fclose(f);
	static const size_t pieces[] = { 1, 7, 512, 60000 };
	for (size_t i = 0; i < sizeof pieces / sizeof pieces[0]; i++) {
		memset(&found, 0, sizeof found);
		CHECK(Find_In(text, size, pieces[i]) == DBCSIGNAL_FOUND);
		CHECK(found.id == 0x200U && found.start_bit == 7U && found.length == 16U && found.big_endian && !found.is_signed);
		CHECK(Decodes_To(0x200, 4, (uint8_t[]){ 0x0E, 0x10, 0xFF, 0xFF }, 10.0F));		// 3600 * 0.01 = 36 km/h
	}
	float value;
	CHECK(!DbcSignal_Decode(&found, 0x200, 1, (uint8_t[8]){ 0 }, &value));
	CHECK(!DbcSignal_Decode(&found, 0x201, 8, (uint8_t[8]){ 0 }, &value));
	CHECK(!DbcSignal_Decode(&found, 0x80000200U, 8, (uint8_t[8]){ 0 }, &value));
}

static void Test_Signal_Kinds() {
	// Intel, signed, over a byte border: raw -100 in bits 4 to 15
	CHECK(Find("BO_ 291 M: 8 E\n SG_ Speed : 4|12@1- (0.1,2) [0|0] \"m/s\" E\n" MARK) == DBCSIGNAL_FOUND);
	CHECK(Decodes_To(291, 8, (uint8_t[]){ 0xCF, 0xF9, 0, 0, 0, 0, 0, 0 }, -8.0F));
	// Motorola, signed, 11 bits from bit 2: raw -2
	CHECK(Find("BO_ 291 M: 8 E\n SG_ Speed : 2|11@0- (1,0) [0|0] \"m/s\" E\n" MARK) == DBCSIGNAL_FOUND);
	CHECK(Decodes_To(291, 2, (uint8_t[]){ 0x07, 0xFE }, -2.0F));
	// 32 bits, extended ID, exponent
	CHECK(Find("BO_ 2147483939 M: 8 E\r\n SG_ Speed : 7|32@0- (1E-3,0) [-1.5|1e3] \"MPH\"  E\r\n" DEF "BA_ \"JoulemeterValue\" SG_ 2147483939 Speed \"VehicleSpeed\";") == DBCSIGNAL_FOUND);
	CHECK(Decodes_To(0x80000123U, 8, (uint8_t[]){ 0xFF, 0xFF, 0xD8, 0xF0, 0, 0, 0, 0 }, -4.4704F));
	// Float: 1.5 as IEEE 754, little-endian
	CHECK(Find("BO_ 291 M: 8 E\n SG_ Speed : 0|32@1- (2,0) [0|0] \"m/s\" E\n" MARK "SIG_VALTYPE_ 291 Speed : 1;\n") == DBCSIGNAL_FOUND);
	CHECK(Decodes_To(291, 8, (uint8_t[]){ 0, 0, 0xC0, 0x3F, 0, 0, 0, 0 }, 3.0F));
}

static void Test_Not_Usable() {
	const char *messages = "BO_ 290 Other: 8 E\n SG_ Speed : 0|8@1+ (9,0) [0|0] \"m/s\" E\nBO_ 291 M: 8 E\n SG_ Speed : 0|8@1+ (1,0) [0|0] \"m/s\" E\n SG_ Speed2 : 8|8@1+ (1,0) [0|0] \"m/s\" E\n";
	char text[2000];
#define WITH(rest) (snprintf(text, sizeof text, "%s%s", messages, rest), Find(text))
	CHECK(WITH(MARK) == DBCSIGNAL_FOUND && found.factor == 1.0F);		// Not the signal of the same name in 290
	CHECK(Find("") == DBCSIGNAL_NOT_MARKED);
	CHECK(WITH("") == DBCSIGNAL_NOT_MARKED);
	// The default value alone would mark every signal.
	CHECK(WITH(DEF "BA_DEF_DEF_ \"JoulemeterValue\" \"VehicleSpeed\";\n") == DBCSIGNAL_NOT_MARKED);
	CHECK(WITH(DEF "BA_ \"JoulemeterValue\" SG_ 291 Speed 0;\n") == DBCSIGNAL_NOT_MARKED);
	CHECK(WITH(DEF "BA_ \"Other\" SG_ 291 Speed 1;\n") == DBCSIGNAL_NOT_MARKED);
	CHECK(WITH("BA_ \"JoulemeterValue\" SG_ 291 Speed 1;\n") == DBCSIGNAL_NOT_MARKED);
	// In a comment with line breaks, also with an escaped quote
	CHECK(WITH("CM_ \"text \\\" \n" "BA_ JoulemeterValue\n BO_ 291 M: 8 E\n SG_ Speed : 0|64@1+ (1,0) [0|0] \n\";\n" MARK) == DBCSIGNAL_FOUND);
	CHECK(WITH(MARK "BA_ \"JoulemeterValue\" SG_ 291 Speed2 1;\n") == DBCSIGNAL_UNSUPPORTED);
	CHECK(WITH(DEF "BA_ \"JoulemeterValue\" SG_ 291 Missing 1;\n") == DBCSIGNAL_UNSUPPORTED);
	CHECK(WITH(MARK "SIG_VALTYPE_ 291 Speed : 1;\n") == DBCSIGNAL_UNSUPPORTED);

	static const char *const definitions[] = {
		"0|8@1+ (1,0) [0|0] \"rpm\"", "0|8@1+ (1,0) [0|0] \"\"", "0|33@1+ (1,0) [0|0] \"m/s\"", "0|0@1+ (1,0) [0|0] \"m/s\"",
		"60|8@1+ (1,0) [0|0] \"m/s\"", "57|16@0+ (1,0) [0|0] \"m/s\"", "300|8@1+ (1,0) [0|0] \"m/s\"", "0|8@1 (1,0) [0|0] \"m/s\"", "0|8@1+ (x,0) [0|0] \"m/s\"", "",
	};
	for (size_t i = 0; i < sizeof definitions / sizeof definitions[0]; i++) {
		snprintf(text, sizeof text, "BO_ 291 M: 8 E\n SG_ Speed : %s E\n%s", definitions[i], MARK);
		CHECK(Find(text) == DBCSIGNAL_UNSUPPORTED);
	}
	CHECK(Find("BO_ 291 M: 8 E\n SG_ Speed m0 : 0|8@1+ (1,0) [0|0] \"m/s\" E\n" MARK) == DBCSIGNAL_UNSUPPORTED);
}

int main() {
	Test_Car_Dbc();
	Test_Signal_Kinds();
	Test_Not_Usable();
	if (failures == 0) printf("All DBC signal tests passed\n");
	return failures == 0 ? 0 : 1;
}
