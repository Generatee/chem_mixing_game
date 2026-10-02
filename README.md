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
| Jade | POUR A → TITRATE → STIR NO CUE |
| Violet | POUR A → TITRATE → HEAT FAST → STIR DOUBLE |

ข้อมูลแต่ละขั้นอยู่ใน recipe table และรองรับได้สูงสุด 6 ขั้น สูตรสุ่มทุกครั้งที่เริ่มรอบ; เป้าหมาย POUR สุ่ม ±20% จากค่าฐาน คะแนนของแต่ละขั้นอยู่ในช่วง 0–1000 และคะแนนรอบสำเร็จเป็นค่าเฉลี่ยขั้นทั้งหมด ขั้นที่ fail หรือกด CANCEL ทำให้รอบได้ 0 คะแนน

TITRATE ใช้หน่วย 0.01 mL; endpoint สุ่มในช่วงสูตร (ปัจจุบัน 15–25 mL) แต่ UI เปิดเผยช่วงเท่านั้น ต้องปิดวาล์วด้วย potentiometer ก่อนเริ่ม จากนั้น pot ควบคุมอัตราไหล 0–2 mL/s, POUR เติม 0.05 mL, shock sensor จำลองการเขย่า และ SKILL ยืนยัน endpoint โมเดลกรดแก่–เบสแก่เป็น lookup table 20 จุดพร้อม integer interpolation; เป็นโมเดลเกมเพื่อการเรียน ไม่ใช่ค่าทดลองหรือเครื่องวัด pH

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

RGB แสดงสีผสม A:B ระหว่างเท, สี indicator/flash ระหว่าง TITRATE, สีส้มเมื่ออยู่นอก heat zone ต่อเนื่องอย่างน้อย 2 s, สีประจำสูตรเมื่อสำเร็จ และสีแดงเมื่อ fail ตัวอย่างสีสำเร็จคือ Azure ฟ้า, Amber ส้ม, Jade เขียว และ Violet ม่วง

PC6/PC7/PC8 ไม่ได้ถูกใช้โดย driver ปัจจุบัน และไม่ชนกับปุ่ม, LED, pot, UART, shock sensor หรือ buzzer ที่ระบุด้านบน อย่างไรก็ตาม PC7 ยังเป็น Arduino D9 ด้วย จึงต้องตรวจ pin map/schematic ของ shield ที่เสียบอยู่และอุปกรณ์ภายนอกก่อนต่อสาย; shield ของรายวิชายังไม่ได้ยืนยันว่าใช้ D9 หรือ CN10-19 หรือไม่

ปุ่มเป็น active-low input pull-up; pot ต่อปลายกับ 3V3/GND และ wiper ที่ PA4; shock sensor และ buzzer ใช้ PC2/PC3 ตามตารางเดิม ขา PB3 แชร์กับ SWO บน MCU จึงปิด trace ใน driver เพื่อใช้เป็นปุ่มต่อไป

## หน้าจอและ UART

หน้าจอวาด checklist ของสูตรเต็มเมื่อเปลี่ยน state หรือ step; live update เขียนทับเฉพาะแถวที่เคลื่อนไหวทุก 50 ms รายการ live frame ถูกจำกัดไม่เกิน 483 bytes ตาม test เพื่อไม่เพิ่มภาระ UART จากขนาดเฟรมเดิม TITRATE แสดงปริมาตร วาล์ว ข้อความ `CLOSE STOPCOCK` และ swatch สี ANSI truecolor

เปิด terminal ที่รองรับ ANSI/VT100 และตั้ง 115200 baud, 8N1, ปิด software flow control ตัวอย่างบน iTerm2:

```sh
screen -fn /dev/cu.usbmodemXXXX 115200,cs8,-ixon,-ixoff
```

## ทดสอบและ build

```sh
make test
make demo
```

`make test` ตรวจสูตรทุกแบบ, step score, STIR/HEAT variants, TITRATE endpoint/หยดเกิน/ปิดวาล์วก่อนเริ่ม, pH monotonicity, output/UI และขนาด live UART frame `make demo` เป็น host simulation เท่านั้น

Firmware target สร้างด้วย STM32CubeIDE project build (`make -C Debug all` เมื่อ ARM GCC อยู่ใน PATH) Host build ใช้ stub `Board_Init()` ที่คืน false โดยตั้งใจ เกมไม่ได้ทดสอบบนบอร์ดจริงจนกว่าจะ flash และตรวจ polarity/สาย/อัตรา PWM ด้วยอุปกรณ์

## ขอบเขตมาตรฐาน

ยังไม่ได้ตรวจ MISRA-C checklist 22 ข้อของบริษัท จึงไม่อ้างว่าโค้ดผ่าน MISRA-C; ต้องขอ checklist จากผู้สอน/วิทยากรและทวนกับ codebase ก่อนส่งฉบับสุดท้าย
