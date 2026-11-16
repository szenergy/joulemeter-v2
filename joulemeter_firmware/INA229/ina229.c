#include "ina229.h"

#include <string.h>

#define INA229_MAX_REG_BYTES 5U
#define INA229_SHUNT_CAL_SCALE (13107.2e6f)

static INA229_Handle *g_ina229 = NULL;


// Initialize device handle and store active instance.
void INA229_Init(INA229_Handle *dev, SPI_HandleTypeDef *hspi, float shunt_ohms, float max_current)
{
    if (dev == NULL)
    {
        return;
    }

    dev->hspi = hspi;
    dev->shunt_ohms = shunt_ohms;
    dev->max_current = max_current;
    dev->current_lsb = (max_current > 0.0f) ? (max_current / INA229_CURRENT_LSB_DENOM) : 0.0f;
    dev->zero_current_offset = 0;
    g_ina229 = dev;
}

void INA229_Select_Device(INA229_Handle *dev) {
    g_ina229 = dev;
}

// --- SPI helpers ---
// Build SPI command byte from register and R/W flag.
static uint8_t SPI_BuildCommand(uint8_t reg, uint8_t is_read)
{
    return (uint8_t)(((reg & 0x3FU) << 2) | (is_read ? 0x01U : 0x00U));
}

// Write register payload via SPI.
HAL_StatusTypeDef SPIWriteRegister(uint8_t reg, uint8_t bytes, const uint8_t *data)
{
    uint8_t tx[1U + INA229_MAX_REG_BYTES] = {0};

    if ((g_ina229 == NULL) || (g_ina229->hspi == NULL) || (data == NULL))
    {
        return HAL_ERROR;
    }

    if ((bytes == 0U) || (bytes > INA229_MAX_REG_BYTES))
    {
        return HAL_ERROR;
    }

    tx[0] = SPI_BuildCommand(reg, 0U);
    (void)memcpy(&tx[1], data, bytes);

    return HAL_SPI_Transmit(g_ina229->hspi, tx, (uint16_t)(1U + bytes), HAL_MAX_DELAY);
}

// Read register frame via SPI.
HAL_StatusTypeDef SPIreadregister(uint8_t reg, uint8_t bytes, uint8_t *rx_frame)
{
    uint8_t tx[1U + INA229_MAX_REG_BYTES] = {0};

    if ((g_ina229 == NULL) || (g_ina229->hspi == NULL) || (rx_frame == NULL))
    {
        return HAL_ERROR;
    }

    if ((bytes == 0U) || (bytes > INA229_MAX_REG_BYTES))
    {
        return HAL_ERROR;
    }

    tx[0] = SPI_BuildCommand(reg, 1U);

    if (HAL_SPI_TransmitReceive(g_ina229->hspi, tx, rx_frame, (uint16_t)(1U + bytes), HAL_MAX_DELAY) != HAL_OK)
    {
        return HAL_ERROR;
    }

    return HAL_OK;
}

// Sign-extend 20-bit two's complement to 32-bit.
static int32_t INA229_SignExtend20(uint32_t value)
{
    if (value & 0x00080000U)
    {
        value |= 0xFFF00000U;
    }
    return (int32_t)value;
}

// Sign-extend 40-bit two's complement to 64-bit.
static int64_t INA229_SignExtend40(uint64_t value)
{
    if (value & (1ULL << 39))
    {
        value |= 0xFFFFFF0000000000ULL;
    }
    return (int64_t)value;
}

// Read raw register bytes.
static HAL_StatusTypeDef INA229_ReadBytes(uint8_t reg, uint8_t bytes, uint8_t *data)
{
    uint8_t rx[1U + INA229_MAX_REG_BYTES] = {0};
    uint8_t i;

    if ((bytes == 0U) || (bytes > INA229_MAX_REG_BYTES))
    {
        return HAL_ERROR;
    }

    if (SPIreadregister(reg, bytes, rx) != HAL_OK)
    {
        return HAL_ERROR;
    }

    for (i = 0U; i < bytes; i++)
    {
        data[i] = rx[1U + i];
    }

    return HAL_OK;
}

// Write 16-bit register value.
static HAL_StatusTypeDef INA229_WriteU16(uint8_t reg, uint16_t value)
{
    uint8_t data[2];
    data[0] = (uint8_t)(value >> 8);
    data[1] = (uint8_t)(value & 0xFFU);
    return SPIWriteRegister(reg, 2U, data);
}

// Read 16-bit register value.
static HAL_StatusTypeDef INA229_ReadU16(uint8_t reg, uint16_t *value)
{
    uint8_t data[2];
    if (INA229_ReadBytes(reg, 2U, data) != HAL_OK)
    {
        return HAL_ERROR;
    }
    *value = (uint16_t)((uint16_t)data[0] << 8) | data[1];
    return HAL_OK;
}

// Read 24-bit register value.
static HAL_StatusTypeDef INA229_ReadU24(uint8_t reg, uint32_t *value)
{
    uint8_t data[3];
    if (INA229_ReadBytes(reg, 3U, data) != HAL_OK)
    {
        return HAL_ERROR;
    }
    *value = ((uint32_t)data[0] << 16) | ((uint32_t)data[1] << 8) | data[2];
    return HAL_OK;
}

// Read 40-bit register value.
static HAL_StatusTypeDef INA229_ReadU40(uint8_t reg, uint64_t *value)
{
    uint8_t data[5];
    uint8_t i;

    if (INA229_ReadBytes(reg, 5U, data) != HAL_OK)
    {
        return HAL_ERROR;
    }

    *value = 0U;
    for (i = 0U; i < 5U; i++)
    {
        *value = (*value << 8) | data[i];
    }
    return HAL_OK;
}

// --- Register 0x00: CONFIG ---
// Trigger device reset.
void INA229_Reset(void)
{
    uint16_t value = 0U;
    if (INA229_ReadU16(INA229_REG_CONFIG, &value) != HAL_OK)
    {
        return;
    }
    value |= INA229_CONFIG_RST;
    (void)INA229_WriteU16(INA229_REG_CONFIG, value);
}

// Enable or clear accumulation reset.
HAL_StatusTypeDef INA229_SetAccumulation(uint8_t value)
{
    uint16_t reg = 0U;
    if (value > 1U)
    {
        return HAL_ERROR;
    }
    if (INA229_ReadU16(INA229_REG_CONFIG, &reg) != HAL_OK)
    {
        return HAL_ERROR;
    }
    if (value == 1U)
    {
        reg |= INA229_CONFIG_RSTACC;
    }
    else
    {
        reg &= (uint16_t)~INA229_CONFIG_RSTACC;
    }
    return INA229_WriteU16(INA229_REG_CONFIG, reg);
}

// Read accumulation reset state.
uint8_t INA229_GetAccumulation(void)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_CONFIG, &reg) != HAL_OK)
    {
        return 0U;
    }
    return (uint8_t)((reg & INA229_CONFIG_RSTACC) != 0U);
}

// Set conversion delay steps.
void INA229_SetConversionDelay(uint8_t steps)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_CONFIG, &reg) != HAL_OK)
    {
        return;
    }
    reg &= (uint16_t)~INA229_CONFIG_CONVDLY_Msk;
    reg |= (uint16_t)((uint16_t)steps << INA229_CONFIG_CONVDLY_Pos);
    (void)INA229_WriteU16(INA229_REG_CONFIG, reg);
}

// Get conversion delay steps.
uint8_t INA229_GetConversionDelay(void)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_CONFIG, &reg) != HAL_OK)
    {
        return 0U;
    }
    return (uint8_t)((reg & INA229_CONFIG_CONVDLY_Msk) >> INA229_CONFIG_CONVDLY_Pos);
}

// Enable or disable temperature compensation.
void INA229_SetTemperatureCompensation(uint8_t on)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_CONFIG, &reg) != HAL_OK)
    {
        return;
    }
    if (on != 0U)
    {
        reg |= INA229_CONFIG_TEMPCOMP;
    }
    else
    {
        reg &= (uint16_t)~INA229_CONFIG_TEMPCOMP;
    }
    (void)INA229_WriteU16(INA229_REG_CONFIG, reg);
}

// Read temperature compensation state.
uint8_t INA229_GetTemperatureCompensation(void)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_CONFIG, &reg) != HAL_OK)
    {
        return 0U;
    }
    return (uint8_t)((reg & INA229_CONFIG_TEMPCOMP) != 0U);
}

// Set ADC range selection.
HAL_StatusTypeDef INA229_SetADCRange(uint8_t flag)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_CONFIG, &reg) != HAL_OK)
    {
        return HAL_ERROR;
    }
    if (flag != 0U)
    {
        reg |= INA229_CONFIG_ADCRANGE_40mV;
    }
    else
    {
        reg &= (uint16_t)~INA229_CONFIG_ADCRANGE_Msk;
    }
    return INA229_WriteU16(INA229_REG_CONFIG, reg);
}

// Get ADC range selection.
uint8_t INA229_GetADCRange(void)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_CONFIG, &reg) != HAL_OK)
    {
        return 0U;
    }
    return (uint8_t)((reg & INA229_CONFIG_ADCRANGE_Msk) != 0U);
}

// --- Register 0x01: ADC_CONFIG ---
// Set ADC operating mode.
HAL_StatusTypeDef INA229_SetMode(uint8_t mode)
{
    uint16_t reg = 0U;
    if (mode > 0x0FU)
    {
        return HAL_ERROR;
    }
    if (INA229_ReadU16(INA229_REG_ADC_CONFIG, &reg) != HAL_OK)
    {
        return HAL_ERROR;
    }
    reg &= (uint16_t)~INA229_ADC_CONFIG_MODE_Msk;
    reg |= (uint16_t)((uint16_t)mode << INA229_ADC_CONFIG_MODE_Pos);
    return INA229_WriteU16(INA229_REG_ADC_CONFIG, reg);
}

// Get ADC operating mode.
uint8_t INA229_GetMode(void)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_ADC_CONFIG, &reg) != HAL_OK)
    {
        return 0U;
    }
    return (uint8_t)((reg & INA229_ADC_CONFIG_MODE_Msk) >> INA229_ADC_CONFIG_MODE_Pos);
}

// Set bus voltage conversion time.
HAL_StatusTypeDef INA229_SetBusVoltageConversionTime(uint8_t bvct)
{
    uint16_t reg = 0U;
    if (bvct > 7U)
    {
        return HAL_ERROR;
    }
    if (INA229_ReadU16(INA229_REG_ADC_CONFIG, &reg) != HAL_OK)
    {
        return HAL_ERROR;
    }
    reg &= (uint16_t)~INA229_ADC_CONFIG_VBUSCT_Msk;
    reg |= (uint16_t)((uint16_t)bvct << INA229_ADC_CONFIG_VBUSCT_Pos);
    return INA229_WriteU16(INA229_REG_ADC_CONFIG, reg);
}

// Get bus voltage conversion time.
uint8_t INA229_GetBusVoltageConversionTime(void)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_ADC_CONFIG, &reg) != HAL_OK)
    {
        return 0U;
    }
    return (uint8_t)((reg & INA229_ADC_CONFIG_VBUSCT_Msk) >> INA229_ADC_CONFIG_VBUSCT_Pos);
}

// Set shunt voltage conversion time.
HAL_StatusTypeDef INA229_SetShuntVoltageConversionTime(uint8_t svct)
{
    uint16_t reg = 0U;
    if (svct > 7U)
    {
        return HAL_ERROR;
    }
    if (INA229_ReadU16(INA229_REG_ADC_CONFIG, &reg) != HAL_OK)
    {
        return HAL_ERROR;
    }
    reg &= (uint16_t)~INA229_ADC_CONFIG_VSHCT_Msk;
    reg |= (uint16_t)((uint16_t)svct << INA229_ADC_CONFIG_VSHCT_Pos);
    return INA229_WriteU16(INA229_REG_ADC_CONFIG, reg);
}

// Get shunt voltage conversion time.
uint8_t INA229_GetShuntVoltageConversionTime(void)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_ADC_CONFIG, &reg) != HAL_OK)
    {
        return 0U;
    }
    return (uint8_t)((reg & INA229_ADC_CONFIG_VSHCT_Msk) >> INA229_ADC_CONFIG_VSHCT_Pos);
}

// Set temperature conversion time.
HAL_StatusTypeDef INA229_SetTemperatureConversionTime(uint8_t tct)
{
    uint16_t reg = 0U;
    if (tct > 7U)
    {
        return HAL_ERROR;
    }
    if (INA229_ReadU16(INA229_REG_ADC_CONFIG, &reg) != HAL_OK)
    {
        return HAL_ERROR;
    }
    reg &= (uint16_t)~INA229_ADC_CONFIG_VTCT_Msk;
    reg |= (uint16_t)((uint16_t)tct << INA229_ADC_CONFIG_VTCT_Pos);
    return INA229_WriteU16(INA229_REG_ADC_CONFIG, reg);
}

// Get temperature conversion time.
uint8_t INA229_GetTemperatureConversionTime(void)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_ADC_CONFIG, &reg) != HAL_OK)
    {
        return 0U;
    }
    return (uint8_t)((reg & INA229_ADC_CONFIG_VTCT_Msk) >> INA229_ADC_CONFIG_VTCT_Pos);
}

// Set ADC averaging.
HAL_StatusTypeDef INA229_SetAverage(uint8_t avg)
{
    uint16_t reg = 0U;
    if (avg > 7U)
    {
        return HAL_ERROR;
    }
    if (INA229_ReadU16(INA229_REG_ADC_CONFIG, &reg) != HAL_OK)
    {
        return HAL_ERROR;
    }
    reg &= (uint16_t)~INA229_ADC_CONFIG_AVG_Msk;
    reg |= (uint16_t)avg;
    return INA229_WriteU16(INA229_REG_ADC_CONFIG, reg);
}

// Get ADC averaging.
uint8_t INA229_GetAverage(void)
{
    uint16_t reg = 0U;
    if (INA229_ReadU16(INA229_REG_ADC_CONFIG, &reg) != HAL_OK)
    {
        return 0U;
    }
    return (uint8_t)(reg & INA229_ADC_CONFIG_AVG_Msk);
}

// --- Register 0x02: SHUNT_CAL ---
// Configure shunt and max current, write SHUNT_CAL.
int INA229_SetMaxCurrentShunt(float max_current, float shunt_ohms)
{
    float shunt_cal;
    uint16_t reg;

    if (shunt_ohms < 0.0001f)
    {
        return -2;
    }

    if ((g_ina229 == NULL) || (g_ina229->hspi == NULL))
    {
        return -1;
    }

    g_ina229->max_current = max_current;
    g_ina229->shunt_ohms = shunt_ohms;
    g_ina229->current_lsb = (max_current > 0.0f) ? (max_current / INA229_CURRENT_LSB_DENOM) : 0.0f;

    shunt_cal = INA229_SHUNT_CAL_SCALE * g_ina229->current_lsb * g_ina229->shunt_ohms;
    if (INA229_GetADCRange() != 0U)
    {
        shunt_cal *= 4.0f;
    }

    reg = (uint16_t)shunt_cal;
    if (INA229_WriteU16(INA229_REG_SHUNT_CAL, reg) != HAL_OK)
    {
        return -3;
    }

    return 0;
}

// Get configured max current.
float INA229_GetMaxCurrent(void)
{
    return ((g_ina229 != NULL) && (g_ina229->hspi != NULL)) ? g_ina229->max_current : 0.0f;
}

// Get configured shunt resistance.
float INA229_GetShunt(void)
{
    return ((g_ina229 != NULL) && (g_ina229->hspi != NULL)) ? g_ina229->shunt_ohms : 0.0f;
}

// Get current LSB size.
float INA229_GetCurrentLSB(void)
{
    return ((g_ina229 != NULL) && (g_ina229->hspi != NULL)) ? g_ina229->current_lsb : 0.0f;
}

// --- Register 0x03: SHUNT_TEMPCO ---
// Set shunt temperature coefficient.
HAL_StatusTypeDef INA229_SetShuntTemperatureCoefficient(uint16_t ppm)
{
    if (ppm > 16383U)
    {
        return HAL_ERROR;
    }
    return INA229_WriteU16(INA229_REG_SHUNT_TEMPCO, ppm);
}

// Get shunt temperature coefficient.
uint16_t INA229_GetShuntTemperatureCoefficient(void)
{
    uint16_t value = 0U;
    (void)INA229_ReadU16(INA229_REG_SHUNT_TEMPCO, &value);
    return value;
}

// --- Register 0x04: VSHUNT ---
// Read shunt voltage in volts.
float INA229_GetShuntVoltage(void)
{
    uint32_t raw = 0U;
    float shunt_lsb = 312.5e-9f;

    if (INA229_ReadU24(INA229_REG_VSHUNT, &raw) != HAL_OK)
    {
        return 0.0f;
    }

    if (INA229_GetADCRange() != 0U)
    {
        shunt_lsb = 78.125e-9f;
    }

    raw >>= 4;
    return (float)INA229_SignExtend20(raw) * shunt_lsb;
}

// Read raw shunt voltage (signed, 20-bit sign-extended).
int32_t INA229_GetShuntVoltageRaw(void)
{
    uint32_t raw = 0U;

    if (INA229_ReadU24(INA229_REG_VSHUNT, &raw) != HAL_OK)
    {
        return 0;
    }

    raw >>= 4;
    return INA229_SignExtend20(raw);
}

// --- Register 0x05: VBUS ---
// Read bus voltage in volts.
float INA229_GetBusVoltage(void)
{
    uint32_t value = 0U;
    float bus_lsb = 195.3125e-6f;

    if (INA229_ReadU24(INA229_REG_VBUS, &value) != HAL_OK)
    {
        return 0.0f;
    }

    value >>= 4;
    return (float)value * bus_lsb;
}

// --- Register 0x06: DIETEMP ---
// Read die temperature in Celsius.
float INA229_GetTemperature(void)
{
    uint16_t raw = 0U;
    float lsb = 7.8125e-3f;

    if (INA229_ReadU16(INA229_REG_DIETEMP, &raw) != HAL_OK)
    {
        return 0.0f;
    }

    return (float)raw * lsb;
}

// --- Register 0x07: CURRENT ---
// Read current in amperes.
float INA229_GetCurrent(void)
{
    uint32_t raw = 0U;

    if (INA229_ReadU24(INA229_REG_CURRENT, &raw) != HAL_OK)
    {
        return 0.0f;
    }

    raw >>= 4;
    return (float)INA229_SignExtend20(raw) * ((g_ina229 != NULL) ? g_ina229->current_lsb : 0.0f);
}

// --- Register 0x08: POWER ---
// Read power in watts.
float INA229_GetPower(void)
{
    uint32_t raw = 0U;
    float lsb = ((g_ina229 != NULL) ? (3.2f * g_ina229->current_lsb) : 0.0f);

    if (INA229_ReadU24(INA229_REG_POWER, &raw) != HAL_OK)
    {
        return 0.0f;
    }

    return (float)raw * lsb;
}

// --- Register 0x09: ENERGY ---
// Read energy in joules.
double INA229_GetEnergy(void)
{
    uint64_t raw = 0U;
    double lsb = ((g_ina229 != NULL) ? (16.0 * 3.2 * (double)g_ina229->current_lsb) : 0.0);

    if (INA229_ReadU40(INA229_REG_ENERGY, &raw) != HAL_OK)
    {
        return 0.0;
    }

    return (double)raw * lsb;
}

// --- Register 0x0A: CHARGE ---
// Read charge in coulombs.
double INA229_GetCharge(void)
{
    uint64_t raw = 0U;
    double lsb = ((g_ina229 != NULL) ? (double)g_ina229->current_lsb : 0.0);

    if (INA229_ReadU40(INA229_REG_CHARGE, &raw) != HAL_OK)
    {
        return 0.0;
    }

    return (double)INA229_SignExtend40(raw) * lsb;
}

// --- Register 0x0B: DIAG_ALRT ---
// Write diagnostic alert register.
void INA229_SetDiagnoseAlert(uint16_t flags)
{
    (void)INA229_WriteU16(INA229_REG_DIAG_ALRT, flags);
}

// Read diagnostic alert register.
uint16_t INA229_GetDiagnoseAlert(void)
{
    uint16_t value = 0U;
    (void)INA229_ReadU16(INA229_REG_DIAG_ALRT, &value);
    return value;
}

// Set diagnostic alert bit.
void INA229_SetDiagnoseAlertBit(uint8_t bit)
{
    uint16_t value = 0U;
    uint16_t mask = (uint16_t)(1U << bit);
    if (INA229_ReadU16(INA229_REG_DIAG_ALRT, &value) != HAL_OK)
    {
        return;
    }
    if ((value & mask) == 0U)
    {
        value |= mask;
        (void)INA229_WriteU16(INA229_REG_DIAG_ALRT, value);
    }
}

// Clear diagnostic alert bit.
void INA229_ClearDiagnoseAlertBit(uint8_t bit)
{
    uint16_t value = 0U;
    uint16_t mask = (uint16_t)(1U << bit);
    if (INA229_ReadU16(INA229_REG_DIAG_ALRT, &value) != HAL_OK)
    {
        return;
    }
    if ((value & mask) != 0U)
    {
        value &= (uint16_t)~mask;
        (void)INA229_WriteU16(INA229_REG_DIAG_ALRT, value);
    }
}

// Read diagnostic alert bit.
uint16_t INA229_GetDiagnoseAlertBit(uint8_t bit)
{
    uint16_t value = 0U;
    if (INA229_ReadU16(INA229_REG_DIAG_ALRT, &value) != HAL_OK)
    {
        return 0U;
    }
    return (uint16_t)((value >> bit) & 0x01U);
}

// --- Register 0x0C: SOVL ---
// Set shunt overvoltage threshold.
void INA229_SetShuntOvervoltageTH(uint16_t threshold)
{
    (void)INA229_WriteU16(INA229_REG_SOVL, threshold);
}

// Get shunt overvoltage threshold.
uint16_t INA229_GetShuntOvervoltageTH(void)
{
    uint16_t value = 0U;
    (void)INA229_ReadU16(INA229_REG_SOVL, &value);
    return value;
}

// --- Register 0x0D: SUVL ---
// Set shunt undervoltage threshold.
void INA229_SetShuntUndervoltageTH(uint16_t threshold)
{
    (void)INA229_WriteU16(INA229_REG_SUVL, threshold);
}

// Get shunt undervoltage threshold.
uint16_t INA229_GetShuntUndervoltageTH(void)
{
    uint16_t value = 0U;
    (void)INA229_ReadU16(INA229_REG_SUVL, &value);
    return value;
}

// --- Register 0x0E: BOVL ---
// Set bus overvoltage threshold.
void INA229_SetBusOvervoltageTH(uint16_t threshold)
{
    if (threshold > 0x7FFFU)
    {
        return;
    }
    (void)INA229_WriteU16(INA229_REG_BOVL, threshold);
}

// Get bus overvoltage threshold.
uint16_t INA229_GetBusOvervoltageTH(void)
{
    uint16_t value = 0U;
    (void)INA229_ReadU16(INA229_REG_BOVL, &value);
    return value;
}

// --- Register 0x0F: BUVL ---
// Set bus undervoltage threshold.
void INA229_SetBusUndervoltageTH(uint16_t threshold)
{
    if (threshold > 0x7FFFU)
    {
        return;
    }
    (void)INA229_WriteU16(INA229_REG_BUVL, threshold);
}

// Get bus undervoltage threshold.
uint16_t INA229_GetBusUndervoltageTH(void)
{
    uint16_t value = 0U;
    (void)INA229_ReadU16(INA229_REG_BUVL, &value);
    return value;
}

// --- Register 0x10: TEMP_LIMIT ---
// Set temperature over-limit threshold.
void INA229_SetTemperatureOverLimitTH(uint16_t threshold)
{
    (void)INA229_WriteU16(INA229_REG_TEMP_LIMIT, threshold);
}

// Get temperature over-limit threshold.
uint16_t INA229_GetTemperatureOverLimitTH(void)
{
    uint16_t value = 0U;
    (void)INA229_ReadU16(INA229_REG_TEMP_LIMIT, &value);
    return value;
}

// --- Register 0x11: PWR_LIMIT ---
// Set power over-limit threshold.
void INA229_SetPowerOverLimitTH(uint16_t threshold)
{
    (void)INA229_WriteU16(INA229_REG_PWR_LIMIT, threshold);
}

// Get power over-limit threshold.
uint16_t INA229_GetPowerOverLimitTH(void)
{
    uint16_t value = 0U;
    (void)INA229_ReadU16(INA229_REG_PWR_LIMIT, &value);
    return value;
}

// --- Register 0x3E: MANUFACTURER_ID ---
// Read manufacturer ID.
uint16_t INA229_GetManufacturer(void)
{
    uint16_t value = 0U;
    (void)INA229_ReadU16(INA229_REG_MANUFACTURER_ID, &value);
    return value;
}

// --- Register 0x3F: DEVICE_ID ---
// Read device ID.
uint16_t INA229_GetID(void)
{
    uint16_t value = 0U;
    (void)INA229_ReadU16(INA229_REG_DEVICE_ID, &value);
    return (uint16_t)((value >> 4) & 0x0FFFU);
}

// Read device revision.
uint16_t INA229_GetRevision(void)
{
    uint16_t value = 0U;
    (void)INA229_ReadU16(INA229_REG_DEVICE_ID, &value);
    return (uint16_t)(value & 0x000FU);
}
