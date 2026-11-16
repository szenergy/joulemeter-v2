#ifndef INA229_H
#define INA229_H

#include <stdint.h>
#include "stm32l4xx_hal.h"

#define INA229_CURRENT_LSB_DENOM (524288.0f)

/* INA229 register map (Table 7-3) */
#define INA229_REG_CONFIG            0x00U
#define INA229_REG_ADC_CONFIG        0x01U
#define INA229_REG_SHUNT_CAL         0x02U
#define INA229_REG_SHUNT_TEMPCO      0x03U
#define INA229_REG_VSHUNT            0x04U
#define INA229_REG_VBUS              0x05U
#define INA229_REG_DIETEMP           0x06U
#define INA229_REG_CURRENT           0x07U
#define INA229_REG_POWER             0x08U
#define INA229_REG_ENERGY            0x09U
#define INA229_REG_CHARGE            0x0AU
#define INA229_REG_DIAG_ALRT         0x0BU
#define INA229_REG_SOVL              0x0CU
#define INA229_REG_SUVL              0x0DU
#define INA229_REG_BOVL              0x0EU
#define INA229_REG_BUVL              0x0FU
#define INA229_REG_TEMP_LIMIT        0x10U
#define INA229_REG_PWR_LIMIT         0x11U
#define INA229_REG_MANUFACTURER_ID   0x3EU
#define INA229_REG_DEVICE_ID         0x3FU

/* CONFIG register fields */
#define INA229_CONFIG_RST_Pos        15U
#define INA229_CONFIG_RST_Msk        (0x1U << INA229_CONFIG_RST_Pos)
#define INA229_CONFIG_RST            INA229_CONFIG_RST_Msk

#define INA229_CONFIG_RSTACC_Pos     14U
#define INA229_CONFIG_RSTACC_Msk     (0x1U << INA229_CONFIG_RSTACC_Pos)
#define INA229_CONFIG_RSTACC         INA229_CONFIG_RSTACC_Msk

#define INA229_CONFIG_CONVDLY_Pos    6U
#define INA229_CONFIG_CONVDLY_Msk    (0xFFU << INA229_CONFIG_CONVDLY_Pos)

#define INA229_CONFIG_TEMPCOMP_Pos   5U
#define INA229_CONFIG_TEMPCOMP_Msk   (0x1U << INA229_CONFIG_TEMPCOMP_Pos)
#define INA229_CONFIG_TEMPCOMP       INA229_CONFIG_TEMPCOMP_Msk

#define INA229_CONFIG_ADCRANGE_Pos   4U
#define INA229_CONFIG_ADCRANGE_Msk   (0x1U << INA229_CONFIG_ADCRANGE_Pos)
#define INA229_CONFIG_ADCRANGE_163mV (0x0U << INA229_CONFIG_ADCRANGE_Pos)
#define INA229_CONFIG_ADCRANGE_40mV  (0x1U << INA229_CONFIG_ADCRANGE_Pos)

/* ADC_CONFIG register fields */
#define INA229_ADC_CONFIG_MODE_Pos   12U
#define INA229_ADC_CONFIG_MODE_Msk   (0xFU << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_SHUTDOWN                     (0x0U << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_TRIG_BUS                     (0x1U << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_TRIG_SHUNT                   (0x2U << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_TRIG_SHUNT_BUS               (0x3U << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_TRIG_TEMP                    (0x4U << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_TRIG_TEMP_BUS                (0x5U << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_TRIG_TEMP_SHUNT              (0x6U << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_TRIG_BUS_SHUNT_TEMP          (0x7U << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_SHUTDOWN_ALT                 (0x8U << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_CONT_BUS                     (0x9U << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_CONT_SHUNT                   (0xAU << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_CONT_SHUNT_BUS               (0xBU << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_CONT_TEMP                    (0xCU << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_CONT_BUS_TEMP                (0xDU << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_CONT_TEMP_SHUNT              (0xEU << INA229_ADC_CONFIG_MODE_Pos)
#define INA229_ADC_CONFIG_MODE_CONT_BUS_SHUNT_TEMP          (0xFU << INA229_ADC_CONFIG_MODE_Pos)

#define INA229_ADC_CONFIG_VBUSCT_Pos 9U
#define INA229_ADC_CONFIG_VBUSCT_Msk (0x7U << INA229_ADC_CONFIG_VBUSCT_Pos)
#define INA229_ADC_CONFIG_VBUSCT_50US   (0x0U << INA229_ADC_CONFIG_VBUSCT_Pos)
#define INA229_ADC_CONFIG_VBUSCT_84US   (0x1U << INA229_ADC_CONFIG_VBUSCT_Pos)
#define INA229_ADC_CONFIG_VBUSCT_150US  (0x2U << INA229_ADC_CONFIG_VBUSCT_Pos)
#define INA229_ADC_CONFIG_VBUSCT_280US  (0x3U << INA229_ADC_CONFIG_VBUSCT_Pos)
#define INA229_ADC_CONFIG_VBUSCT_540US  (0x4U << INA229_ADC_CONFIG_VBUSCT_Pos)
#define INA229_ADC_CONFIG_VBUSCT_1052US (0x5U << INA229_ADC_CONFIG_VBUSCT_Pos)
#define INA229_ADC_CONFIG_VBUSCT_2074US (0x6U << INA229_ADC_CONFIG_VBUSCT_Pos)
#define INA229_ADC_CONFIG_VBUSCT_4120US (0x7U << INA229_ADC_CONFIG_VBUSCT_Pos)

#define INA229_ADC_CONFIG_VSHCT_Pos  6U
#define INA229_ADC_CONFIG_VSHCT_Msk  (0x7U << INA229_ADC_CONFIG_VSHCT_Pos)
#define INA229_ADC_CONFIG_VSHCT_50US   (0x0U << INA229_ADC_CONFIG_VSHCT_Pos)
#define INA229_ADC_CONFIG_VSHCT_84US   (0x1U << INA229_ADC_CONFIG_VSHCT_Pos)
#define INA229_ADC_CONFIG_VSHCT_150US  (0x2U << INA229_ADC_CONFIG_VSHCT_Pos)
#define INA229_ADC_CONFIG_VSHCT_280US  (0x3U << INA229_ADC_CONFIG_VSHCT_Pos)
#define INA229_ADC_CONFIG_VSHCT_540US  (0x4U << INA229_ADC_CONFIG_VSHCT_Pos)
#define INA229_ADC_CONFIG_VSHCT_1052US (0x5U << INA229_ADC_CONFIG_VSHCT_Pos)
#define INA229_ADC_CONFIG_VSHCT_2074US (0x6U << INA229_ADC_CONFIG_VSHCT_Pos)
#define INA229_ADC_CONFIG_VSHCT_4120US (0x7U << INA229_ADC_CONFIG_VSHCT_Pos)

#define INA229_ADC_CONFIG_VTCT_Pos   3U
#define INA229_ADC_CONFIG_VTCT_Msk   (0x7U << INA229_ADC_CONFIG_VTCT_Pos)
#define INA229_ADC_CONFIG_VTCT_50US   (0x0U << INA229_ADC_CONFIG_VTCT_Pos)
#define INA229_ADC_CONFIG_VTCT_84US   (0x1U << INA229_ADC_CONFIG_VTCT_Pos)
#define INA229_ADC_CONFIG_VTCT_150US  (0x2U << INA229_ADC_CONFIG_VTCT_Pos)
#define INA229_ADC_CONFIG_VTCT_280US  (0x3U << INA229_ADC_CONFIG_VTCT_Pos)
#define INA229_ADC_CONFIG_VTCT_540US  (0x4U << INA229_ADC_CONFIG_VTCT_Pos)
#define INA229_ADC_CONFIG_VTCT_1052US (0x5U << INA229_ADC_CONFIG_VTCT_Pos)
#define INA229_ADC_CONFIG_VTCT_2074US (0x6U << INA229_ADC_CONFIG_VTCT_Pos)
#define INA229_ADC_CONFIG_VTCT_4120US (0x7U << INA229_ADC_CONFIG_VTCT_Pos)

#define INA229_ADC_CONFIG_AVG_Pos    0U
#define INA229_ADC_CONFIG_AVG_Msk    (0x7U << INA229_ADC_CONFIG_AVG_Pos)
#define INA229_ADC_CONFIG_AVG_1      (0x0U << INA229_ADC_CONFIG_AVG_Pos)
#define INA229_ADC_CONFIG_AVG_4      (0x1U << INA229_ADC_CONFIG_AVG_Pos)
#define INA229_ADC_CONFIG_AVG_16     (0x2U << INA229_ADC_CONFIG_AVG_Pos)
#define INA229_ADC_CONFIG_AVG_64     (0x3U << INA229_ADC_CONFIG_AVG_Pos)
#define INA229_ADC_CONFIG_AVG_128    (0x4U << INA229_ADC_CONFIG_AVG_Pos)
#define INA229_ADC_CONFIG_AVG_256    (0x5U << INA229_ADC_CONFIG_AVG_Pos)
#define INA229_ADC_CONFIG_AVG_512    (0x6U << INA229_ADC_CONFIG_AVG_Pos)
#define INA229_ADC_CONFIG_AVG_1024   (0x7U << INA229_ADC_CONFIG_AVG_Pos)

/* DIAG_ALRT register fields */
#define INA229_DIAG_ALRT_ALATCH_Pos  15U
#define INA229_DIAG_ALRT_ALATCH_Msk  (0x1U << INA229_DIAG_ALRT_ALATCH_Pos)
#define INA229_DIAG_ALRT_ALATCH      INA229_DIAG_ALRT_ALATCH_Msk

#define INA229_DIAG_ALRT_CNVR_Pos    14U
#define INA229_DIAG_ALRT_CNVR_Msk    (0x1U << INA229_DIAG_ALRT_CNVR_Pos)
#define INA229_DIAG_ALRT_CNVR        INA229_DIAG_ALRT_CNVR_Msk

#define INA229_DIAG_ALRT_SLOWALERT_Pos 13U
#define INA229_DIAG_ALRT_SLOWALERT_Msk (0x1U << INA229_DIAG_ALRT_SLOWALERT_Pos)
#define INA229_DIAG_ALRT_SLOWALERT     INA229_DIAG_ALRT_SLOWALERT_Msk

#define INA229_DIAG_ALRT_APOL_Pos    12U
#define INA229_DIAG_ALRT_APOL_Msk    (0x1U << INA229_DIAG_ALRT_APOL_Pos)
#define INA229_DIAG_ALRT_APOL        INA229_DIAG_ALRT_APOL_Msk

#define INA229_DIAG_ALRT_ENERGYOF_Pos 11U
#define INA229_DIAG_ALRT_ENERGYOF_Msk (0x1U << INA229_DIAG_ALRT_ENERGYOF_Pos)
#define INA229_DIAG_ALRT_ENERGYOF     INA229_DIAG_ALRT_ENERGYOF_Msk

#define INA229_DIAG_ALRT_CHARGEOF_Pos 10U
#define INA229_DIAG_ALRT_CHARGEOF_Msk (0x1U << INA229_DIAG_ALRT_CHARGEOF_Pos)
#define INA229_DIAG_ALRT_CHARGEOF     INA229_DIAG_ALRT_CHARGEOF_Msk

#define INA229_DIAG_ALRT_MATHOF_Pos  9U
#define INA229_DIAG_ALRT_MATHOF_Msk  (0x1U << INA229_DIAG_ALRT_MATHOF_Pos)
#define INA229_DIAG_ALRT_MATHOF      INA229_DIAG_ALRT_MATHOF_Msk

#define INA229_DIAG_ALRT_TMPOL_Pos   7U
#define INA229_DIAG_ALRT_TMPOL_Msk   (0x1U << INA229_DIAG_ALRT_TMPOL_Pos)
#define INA229_DIAG_ALRT_TMPOL       INA229_DIAG_ALRT_TMPOL_Msk

#define INA229_DIAG_ALRT_SHNTOL_Pos  6U
#define INA229_DIAG_ALRT_SHNTOL_Msk  (0x1U << INA229_DIAG_ALRT_SHNTOL_Pos)
#define INA229_DIAG_ALRT_SHNTOL      INA229_DIAG_ALRT_SHNTOL_Msk

#define INA229_DIAG_ALRT_SHNTUL_Pos  5U
#define INA229_DIAG_ALRT_SHNTUL_Msk  (0x1U << INA229_DIAG_ALRT_SHNTUL_Pos)
#define INA229_DIAG_ALRT_SHNTUL      INA229_DIAG_ALRT_SHNTUL_Msk

#define INA229_DIAG_ALRT_BUSOL_Pos   4U
#define INA229_DIAG_ALRT_BUSOL_Msk   (0x1U << INA229_DIAG_ALRT_BUSOL_Pos)
#define INA229_DIAG_ALRT_BUSOL       INA229_DIAG_ALRT_BUSOL_Msk

#define INA229_DIAG_ALRT_BUSUL_Pos   3U
#define INA229_DIAG_ALRT_BUSUL_Msk   (0x1U << INA229_DIAG_ALRT_BUSUL_Pos)
#define INA229_DIAG_ALRT_BUSUL       INA229_DIAG_ALRT_BUSUL_Msk

#define INA229_DIAG_ALRT_POL_Pos     2U
#define INA229_DIAG_ALRT_POL_Msk     (0x1U << INA229_DIAG_ALRT_POL_Pos)
#define INA229_DIAG_ALRT_POL         INA229_DIAG_ALRT_POL_Msk

#define INA229_DIAG_ALRT_CNVRF_Pos   1U
#define INA229_DIAG_ALRT_CNVRF_Msk   (0x1U << INA229_DIAG_ALRT_CNVRF_Pos)
#define INA229_DIAG_ALRT_CNVRF       INA229_DIAG_ALRT_CNVRF_Msk

#define INA229_DIAG_ALRT_MEMSTAT_Pos 0U
#define INA229_DIAG_ALRT_MEMSTAT_Msk (0x1U << INA229_DIAG_ALRT_MEMSTAT_Pos)
#define INA229_DIAG_ALRT_MEMSTAT     INA229_DIAG_ALRT_MEMSTAT_Msk

typedef struct
{
    SPI_HandleTypeDef *hspi;
    float shunt_ohms;
    float max_current;
    float current_lsb;
    float zero_current_offset;
} INA229_Handle;

// Application must define INA229_Handle and pass it to INA229_Init().

void INA229_Init(INA229_Handle *dev, SPI_HandleTypeDef *hspi, float shunt_ohms, float max_current);
void INA229_Select_Device(INA229_Handle *dev);
// Write register payload via SPI.
HAL_StatusTypeDef SPIWriteRegister(uint8_t reg, uint8_t bytes, const uint8_t *data);
// Read register frame via SPI.
HAL_StatusTypeDef SPIreadregister(uint8_t reg, uint8_t bytes, uint8_t *rx_frame);

// Read bus voltage in volts.
float INA229_GetBusVoltage(void);
// Read shunt voltage in volts.
float INA229_GetShuntVoltage(void);
// Read raw shunt voltage (signed, 20-bit sign-extended).
int32_t INA229_GetShuntVoltageRaw(void);
// Read current in amperes.
float INA229_GetCurrent(void);
// Read power in watts.
float INA229_GetPower(void);
// Read die temperature in Celsius.
float INA229_GetTemperature(void);
// Read energy in joules.
double INA229_GetEnergy(void);
// Read charge in coulombs.
double INA229_GetCharge(void);

// Trigger device reset.
void INA229_Reset(void);
// Enable or clear accumulation reset.
HAL_StatusTypeDef INA229_SetAccumulation(uint8_t value);
// Read accumulation reset state.
uint8_t INA229_GetAccumulation(void);
// Set conversion delay steps.
void INA229_SetConversionDelay(uint8_t steps);
// Get conversion delay steps.
uint8_t INA229_GetConversionDelay(void);
// Enable or disable temperature compensation.
void INA229_SetTemperatureCompensation(uint8_t on);
// Read temperature compensation state.
uint8_t INA229_GetTemperatureCompensation(void);
// Set ADC range selection.
HAL_StatusTypeDef INA229_SetADCRange(uint8_t flag);
// Get ADC range selection.
uint8_t INA229_GetADCRange(void);

// Set ADC operating mode.
HAL_StatusTypeDef INA229_SetMode(uint8_t mode);
// Get ADC operating mode.
uint8_t INA229_GetMode(void);
// Set bus voltage conversion time.
HAL_StatusTypeDef INA229_SetBusVoltageConversionTime(uint8_t bvct);
// Get bus voltage conversion time.
uint8_t INA229_GetBusVoltageConversionTime(void);
// Set shunt voltage conversion time.
HAL_StatusTypeDef INA229_SetShuntVoltageConversionTime(uint8_t svct);
// Get shunt voltage conversion time.
uint8_t INA229_GetShuntVoltageConversionTime(void);
// Set temperature conversion time.
HAL_StatusTypeDef INA229_SetTemperatureConversionTime(uint8_t tct);
// Get temperature conversion time.
uint8_t INA229_GetTemperatureConversionTime(void);
// Set ADC averaging.
HAL_StatusTypeDef INA229_SetAverage(uint8_t avg);
// Get ADC averaging.
uint8_t INA229_GetAverage(void);

// Configure shunt and max current, write SHUNT_CAL.
int INA229_SetMaxCurrentShunt(float max_current, float shunt_ohms);
// Get configured max current.
float INA229_GetMaxCurrent(void);
// Get configured shunt resistance.
float INA229_GetShunt(void);
// Get current LSB size.
float INA229_GetCurrentLSB(void);

// Set shunt temperature coefficient.
HAL_StatusTypeDef INA229_SetShuntTemperatureCoefficient(uint16_t ppm);
// Get shunt temperature coefficient.
uint16_t INA229_GetShuntTemperatureCoefficient(void);

// Write diagnostic alert register.
void INA229_SetDiagnoseAlert(uint16_t flags);
// Read diagnostic alert register.
uint16_t INA229_GetDiagnoseAlert(void);
// Set diagnostic alert bit.
void INA229_SetDiagnoseAlertBit(uint8_t bit);
// Clear diagnostic alert bit.
void INA229_ClearDiagnoseAlertBit(uint8_t bit);
// Read diagnostic alert bit.
uint16_t INA229_GetDiagnoseAlertBit(uint8_t bit);

// Set shunt overvoltage threshold.
void INA229_SetShuntOvervoltageTH(uint16_t threshold);
// Get shunt overvoltage threshold.
uint16_t INA229_GetShuntOvervoltageTH(void);
// Set shunt undervoltage threshold.
void INA229_SetShuntUndervoltageTH(uint16_t threshold);
// Get shunt undervoltage threshold.
uint16_t INA229_GetShuntUndervoltageTH(void);
// Set bus overvoltage threshold.
void INA229_SetBusOvervoltageTH(uint16_t threshold);
// Get bus overvoltage threshold.
uint16_t INA229_GetBusOvervoltageTH(void);
// Set bus undervoltage threshold.
void INA229_SetBusUndervoltageTH(uint16_t threshold);
// Get bus undervoltage threshold.
uint16_t INA229_GetBusUndervoltageTH(void);
// Set temperature over-limit threshold.
void INA229_SetTemperatureOverLimitTH(uint16_t threshold);
// Get temperature over-limit threshold.
uint16_t INA229_GetTemperatureOverLimitTH(void);
// Set power over-limit threshold.
void INA229_SetPowerOverLimitTH(uint16_t threshold);
// Get power over-limit threshold.
uint16_t INA229_GetPowerOverLimitTH(void);

// Read manufacturer ID.
uint16_t INA229_GetManufacturer(void);
// Read device ID.
uint16_t INA229_GetID(void);
// Read device revision.
uint16_t INA229_GetRevision(void);


#endif /* INA229_H */
