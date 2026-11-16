STM32 library for the INA229, SPI, 20-bit, voltage, current sensor

Description
This repository provides a lightweight C driver for the TI INA229 power monitor over SPI using the STM32 HAL. It covers initialization, register access, and a set of get/set helpers for configuration and measurements. The INA229 measures shunt voltage, bus voltage, current, power, energy, charge, and die temperature with a 20-bit ADC and programmable conversion settings. It also supports alert thresholds and diagnostics.

If you want to use this driver on a different MCU, replace the `SPI_HandleTypeDef` with the SPI handle type of your MCU and adapt the MCU-specific status/error handling to the equivalent error types and return values.

References
```
https://www.ti.com/product/INA229#tech-docs
https://github.com/RobTillaart/INA229
```
