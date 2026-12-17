# test2-mem-test (STM32F103C8T6 Flash / RAM & Full LL Run Case)

C++ `app`-style STM32F103C8T6 (`64 KB Flash / 20 KB RAM`) memory & peripheral test using `porting/examples/stm32f103/hal/` (ST LL drivers + `stm32f1xx_ll_*.h` DTS macros).

## Prerequisites

Place ST CubeMX `Drivers/` (`CMSIS` + `STM32F1xx_HAL_Driver`) and `Core/` (`Inc/stm32f1xx_hal_conf.h`, `Src/system_stm32f1xx.c`) in this directory before configuring:

```bash
cmake -S . -B build_os -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build_os
```

## Measured Footprint & Renode Result (15 `hal_*.c` OBJECT files + 15 active DTS nodes + `BH` + `xtask` + `mini-log`)

- `MinSizeRel` (`-Os`): `FLASH: 50404 B / 64 KB (76.91%)`, `RAM: 9624 B / 20 KB (46.99%)`
- Renode output: `![F103_APP] init done* u=1 l=1/1 s=1/1 t=1 b=1 e=1 n=1 r=1 m=1 w=1 rx=AA 55 12 34 [F103_APP] PASS`
  (`iwdg0` is `disabled` in DTS for Renode because `stm32f103.repl` does not emulate `RCC:CSR LSIRDY`.)
