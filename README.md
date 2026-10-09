# Chemical Mixing Challenge — STM32F411RE

เกมจำลองเตรียมสารเคมีสำหรับบอร์ด NUCLEO-F411RE ใช้ปุ่มและ potentiometer/shock sensor เป็นอินพุต แสดงเกมผ่าน UART terminal และควบคุม LED/buzzer/RGB ผ่าน register drivers

**สถานะ:** สูตรและเกมเพลย์ทำงานใน host simulation; firmware cross-compile/link ผ่านแล้ว ยังไม่ได้ flash หรือทดสอบสายและโมดูลกับบอร์ดจริง

## โครงสร้างโปรแกรม

```text
Application/Inc/game.h       data model ของสูตร, ขั้น, input/output และ API เกม
Application/Src/game.c       recipe runner, state handlers, scoring, pH pure functions
Application/Inc/game_view.h
Application/Src/game_view.c  ANSI dashboard และ live rows
Drivers/Board/Inc/board.h    interface คั่น Application กับฮาร์ดแวร์
Drivers/Board/Src/board.c    register drivers: GPIO/EXTI, ADC, TIM2, TIM3 PWM, USART2
Core/Src/main.c              ส่ง BoardSample → GameInput และ GameOutput → Board
Tests/test_game.c            host tests ไม่ต้องมีบอร์ด
docs/PROGRESS.md             รายงานความคืบหน้า
```

Application ไม่ include `stm32f4xx.h`; ตัวอ่านสูตร dispatch ขั้นปัจจุบันเป็น POUR/STIR/HEAT/TITRATE และแต่ละ handler คืน RUNNING, DONE หรือ FAILED ส่วน Drivers ใช้ register ของ STM32F4 โดยตรง ไม่ใช้ HAL calls กับ peripheral ที่เพิ่มในงานนี้

## สูตรและรูปแบบขั้น

| สูตร | ลำดับขั้น |
|---|---|
| Azure | POUR A → POUR B → STIR NORMAL → HEAT SMOOTH |
| Amber | POUR A → STIR REVERSE → POUR B แบบหนืด → HEAT DART |
| Jade | POUR A → TITRATE → STIR NORMAL |
| Violet | POUR A → TITRATE → HEAT FAST → STIR DOUBLE |

ชื่อ Azure/Amber/Jade/Violet ยังเป็นรหัสสูตรเดิม แต่หน้าจอแสดงชื่อสารจริงประกอบ โดย A/B เป็นชื่อเฉพาะของแต่ละสูตร:

| สูตร | สารที่เตรียมในเกม | A | B | สารที่หยดใน TITRATE |
|---|---|---|---|---|
| Azure | สารละลายคอปเปอร์(II)ซัลเฟต | น้ำกลั่น | คอปเปอร์(II)ซัลเฟต (CuSO₄·5H₂O) | — |
| Amber | สารละลายกลีเซอรอลในน้ำ | น้ำกลั่น | กลีเซอรอล (C₃H₈O₃) | — |
| Jade | สารละลายโซเดียมคลอไรด์ | สารละลาย HCl เจือจาง | — | สารละลาย NaOH |
| Violet | สารละลายโพแทสเซียมคลอไรด์ | สารละลาย HCl เจือจาง | — | สารละลาย KOH |

การเลือกชื่อนี้อิงการละลายคอปเปอร์(II)ซัลเฟตในน้ำและการช่วยละลายด้วยความร้อน ([Oregon State NPIC](https://npic.orst.edu/factsheets/archive/cuso4tech.html)), ความหนืดของกลีเซอรอลที่เข้ากับ B ไหลช้ากว่า ([RPI](https://cefpac.rpi.edu/facilities/glycerinwater-tunnel)), และการไทเทรต HCl ด้วย NaOH หรือ KOH ซึ่งให้ NaCl หรือ KCl ตามลำดับ ([Harper College](https://dept.harpercollege.edu/chemistry/chm/100/dgodambe/thedisk/labtech/titrate.htm), [UT Austin](https://ch302.cm.utexas.edu/chemEQ/neutralizations/)). สีชมพูใน TITRATE เป็นสีของ indicator จำลอง ไม่ใช่สีของ NaCl/KCl; ชื่อสีของรหัสสูตรไม่ใช่สีผลิตภัณฑ์จริง ปริมาณ อัตราไหล และอุณหภูมิในเกมไม่ได้ระบุความเข้มข้นหรือเป็นขั้นตอนทดลองจริง

ข้อมูลแต่ละขั้นอยู่ใน recipe table และรองรับได้สูงสุด 6 ขั้น สูตรสุ่มทุกครั้งที่เริ่มรอบ; เป้าหมาย POUR สุ่ม ±20% จากค่าฐาน คะแนนของแต่ละขั้นอยู่ในช่วง 0–1000 และคะแนนรอบสำเร็จเป็นค่าเฉลี่ยขั้นทั้งหมด ขั้นที่ fail หรือกด CANCEL ทำให้รอบได้ 0 คะแนน

STIR ต้องเจอ skill check อย่างน้อย 3 ครั้ง และระบบยังสุ่ม check ใหม่หลังจบครั้งก่อน 1–2 วินาทีระหว่างที่ progress ไม่เต็ม จำนวนครั้งจริงจึงมากกว่า 3 ได้ คะแนนใช้สัดส่วน hit/perfect จาก check ทั้งหมดที่เกิดขึ้น และหน้าจอแสดง `Checks 4 (min 3)` เมื่อตรวจไปแล้ว 4 ครั้ง ใน DOUBLE โซนที่กดโดนจะหายไปทันที อีกโซนยังอยู่ให้กดต่อ การสุ่ม zone เว้น 13 ช่องจากฝั่งที่ pointer เริ่มวิ่งเสมอ: NORMAL เว้นซ้าย, REVERSE เว้นขวา เพื่อให้มีเวลากดหลัง zone ปรากฏประมาณ 0.5 วินาทีขึ้นไป

HEAT FAST ของสูตร Violet เคลื่อน zone 60 ช่อง/วินาที เปลี่ยนเป้าหมายทุก 1.1–1.6 วินาที ใช้ zone กว้าง 11 ช่อง และผ่อนผัน 0.5 วินาทีหลังเปลี่ยนเป้าหมาย HEAT DART ของ Amber เพิ่ม progress เมื่ออยู่ใน zone ที่ 1.75 หน่วย/ms แทน 2 หน่วย/ms (ช้าลง 12.5%) โดยการเคลื่อน zone ยังเหมือนเดิม ส่วน HEAT SMOOTH และ FAST ใช้อัตราเดิม

TITRATE ใช้หน่วย 0.01 mL ภายในเกม; endpoint สุ่มเป็นจำนวนเต็ม 6–10 mL แต่ไม่แสดงปริมาตร เป้าหมาย หรือ progress บน terminal ให้ดูสีที่ RGB LED แทน กด PB3 (POUR) ค้างเพื่อหยดสารจำลอง 0.20 mL ทุก 100 ms; ปล่อยเพื่อหยุด จึงใช้เวลากดรวมประมาณ 3–5 วินาทีถึงจุดยุติ เขย่า shock sensor ให้สีชมพูวาบค่อย ๆ จางเร็วขึ้น และกด PB4 (SKILL) เพื่อยืนยัน สีชมพูอ่อนหลังเขย่าแสดงว่าใกล้จุดยุติ; ถ้าเติมเกินมาก สีชมพูเข้มจะคงอยู่ TITRATE ไม่มีเวลาจำกัดหรือโบนัสเวลา จึงพักดูสีและเขย่าได้นานเท่าที่ต้องการ กดยืนยันก่อนถึง endpoint หรือเติมเกิน 5 หยดหลัง endpoint จะ fail; ตรง endpoint หรือเกินหนึ่งหยดได้คะแนนเต็มของขั้นนี้ Potentiometer ใช้ใน HEAT เท่านั้น โมเดลกรดแก่–เบสแก่เป็น lookup table 20 จุดพร้อม integer interpolation และปรับสเกลหลัง endpoint ให้เกินหนึ่งหยดยังเป็นชมพูอ่อนที่เขย่าให้สีวาบจางได้; ปริมาตรต่อหยดเป็นสเกลเกม ไม่ใช่ขนาดหยดจริงหรือค่าทดลอง

## Pin map

| อุปกรณ์/สัญญาณ | MCU pin และ peripheral | ตำแหน่ง Nucleo |
|---|---|---|
| START | PA10 / EXTI10 | CN7-33 |
| POUR | PB3 / EXTI3 | CN10-31 |
| SKILL | PB4 / EXTI4 | CN10-27 |
| CANCEL | PB5 / EXTI5 | CN10-29 |
| Potentiometer | PA4 / ADC1_IN4 | CN7-32 หรือ Arduino A2 ที่ CN8-3 |
| LED Blue / Red / Yellow | PA5 / PA6 / PA7 | CN10-11 / CN10-13 / CN10-15 |
| LED Green | PB6 | CN10-17 |
| Shock sensor HW-513 | PC2 / EXTI2 | CN7-35 |
| Buzzer HW-512 | PC3 | CN7-37 |
| UART2 TX/RX | PA2 / PA3, AF7 | CN10-35 / CN10-37; ST-LINK Virtual COM |
| RGB R | PC6 / TIM3_CH1, AF2 | CN10-4 |
| RGB G | PC7 / TIM3_CH2, AF2 | CN10-19; Arduino D9 ที่ CN5-2 |
| RGB B | PC8 / TIM3_CH3, AF2 | CN10-2 |

TIM2 เป็นฐานเวลา 1 ms; TIM3 ใช้ PWM ทั้งสามช่องที่ประมาณ 1 kHz โดยตั้ง `PSC=15`, `ARR=999` ภายใต้ clock 16 MHz ปัจจุบัน ค่า `Board_SetRgb(r,g,b)` ใช้ช่วง 0–1000 และ main ส่งสีผ่าน `GameOutput` แยกจาก driver

### การต่อสาย RGB

| ขาโมดูล RGB | ต่อกับบอร์ดเมื่อเป็น common cathode | ต่อกับบอร์ดเมื่อเป็น common anode |
|---|---|---|
| R | PC6 / CN10-4 | PC6 / CN10-4 |
| G | PC7 / CN10-19 | PC7 / CN10-19 |
| B | PC8 / CN10-2 | PC8 / CN10-2 |
| ขาร่วม `GND` หรือ `VCC` | GND เช่น CN10-20 | +3V3 เช่น CN7-16 |

`Drivers/Board/Inc/board.h` ตั้ง `BOARD_RGB_COMMON_ANODE` เป็น `0U` โดยปริยาย (common cathode); สำหรับ common anode เปลี่ยนเป็น `1U`, แล้ว driver กลับค่า PWM duty ให้ ช่อง R/G/B ต้องมีตัวต้านทานจำกัดกระแสแยกกันถ้าเป็น LED เปล่า: ใช้ประมาณ 220–330 Ω ต่อสี; ถ้าโมดูลมีตัวต้านทานบนแผงอยู่แล้ว ไม่ต้องใส่ซ้ำ ตรวจสกรีน `GND`/`VCC` หรือใช้ diode-test ของ multimeter ยืนยัน common pin ก่อนจ่ายไฟ เพราะยังไม่ได้ตรวจรุ่นโมดูลจริง

RGB LED ใช้แสดงสี indicator และสีชมพูวาบเฉพาะขั้น TITRATE เท่านั้น; เมื่ออยู่ขั้นอื่นหรือหน้าผลลัพธ์ RGB จะดับ LED บนบอร์ดแสดงสถานะแทน: น้ำเงินเมื่อกำลังเล่น, เหลืองเมื่อมี cue, เขียวเมื่อสำเร็จ และแดงเมื่อแพ้หรือคิวอินพุตล้น

PC6/PC7/PC8 ไม่ได้ถูกใช้โดย driver ปัจจุบัน และไม่ชนกับปุ่ม, LED, pot, UART, shock sensor หรือ buzzer ที่ระบุด้านบน อย่างไรก็ตาม PC7 ยังเป็น Arduino D9 ด้วย จึงต้องตรวจ pin map/schematic ของ shield ที่เสียบอยู่และอุปกรณ์ภายนอกก่อนต่อสาย; shield ของรายวิชายังไม่ได้ยืนยันว่าใช้ D9 หรือ CN10-19 หรือไม่

ปุ่มเป็น active-low input pull-up; pot ต่อปลายกับ 3V3/GND และ wiper ที่ PA4; shock sensor และ buzzer ใช้ PC2/PC3 ตามตารางเดิม ขา PB3 แชร์กับ SWO บน MCU จึงปิด trace ใน driver เพื่อใช้เป็นปุ่มต่อไป

## หน้าจอและ UART

หน้าจอวาด checklist ของสูตรเต็มเมื่อเปลี่ยน state หรือ step; live update เขียนทับเฉพาะแถวที่เคลื่อนไหวทุก 50 ms รายการ live frame ถูกจำกัดไม่เกิน 483 bytes ตาม test เพื่อไม่เพิ่มภาระ UART จากขนาดเฟรมเดิม TITRATE แสดงเพียงคำสั่งและระดับการเขย่า โดยเว้นแถว progress/zone/pointer ว่างและให้ดูสีจาก RGB LED จริง

เปิด terminal ที่รองรับ ANSI/VT100 และตั้ง 115200 baud, 8N1, ปิด software flow control ตัวอย่างบน iTerm2:

```sh
screen -fn /dev/cu.usbmodemXXXX 115200,cs8,-ixon,-ixoff
```

## ทดสอบและ build

```sh
make test
make demo
```

`make test` ตรวจสูตรทุกแบบ, step score, STIR ขั้นต่ำ 3 checks ที่ยังเกิดครั้งที่ 4 ได้และนับคะแนนตามจำนวนจริง รวม zone ที่ไม่ชิดฝั่งเริ่ม pointer ใน NORMAL/REVERSE, HEAT variants รวม HEAT FAST ที่ตาม zone ช้า 200 ms ใน 16 รอบสุ่ม, TITRATE แบบกดค้าง/หยดเกิน/พักนานเกิน 90 วินาทีได้/ADC ไม่ทำให้ไหล/การเขย่าทำให้ RGB จาง, pH monotonicity, output/UI และขนาด live UART frame `make demo` เป็น host simulation เท่านั้น

Firmware target สร้างด้วย STM32CubeIDE project build (`make -C Debug all` เมื่อ ARM GCC อยู่ใน PATH) Host build ใช้ stub `Board_Init()` ที่คืน false โดยตั้งใจ เกมไม่ได้ทดสอบบนบอร์ดจริงจนกว่าจะ flash และตรวจ polarity/สาย/อัตรา PWM ด้วยอุปกรณ์

## ขอบเขตมาตรฐาน

ยังไม่ได้ตรวจ MISRA-C checklist 22 ข้อของบริษัท จึงไม่อ้างว่าโค้ดผ่าน MISRA-C; ต้องขอ checklist จากผู้สอน/วิทยากรและทวนกับ codebase ก่อนส่งฉบับสุดท้าย
