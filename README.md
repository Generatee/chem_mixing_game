# Chemical Mixing Challenge — STM32F411RE

โครงโปรเจ็คเกมจำลองผสมสารเคมีสำหรับวิชา Microprocessors and Interfaces

**สถานะ:** Application และ register drivers สำหรับบอร์ดจริงเชื่อมต่อกันแล้ว; ทดสอบ compile/link ผ่าน แต่ยังต้อง flash และทดสอบกับอุปกรณ์จริง

## โครงสร้าง

```text
Application/
  Inc/game.h             สถานะ ข้อมูลเกม อินพุต และ API
  Src/game.c             สูตร PRNG การเท กวน อุณหภูมิ คะแนน และสถิติ
  Inc/game_view.h
  Src/game_view.c        แปลงข้อมูลเกมเป็นข้อความ ANSI
Drivers/
  Board/Inc/board.h      Interface ฮาร์ดแวร์ (ไม่รู้จักกติกาเกม)
  Board/Src/board.c      register drivers: GPIO/EXTI, ADC EOC IRQ, TIM2 IRQ, USART2 TX IRQ, buzzer
  CMSIS/                ไฟล์จาก ST เดิม
  STM32F4xx_HAL_Driver/  ไฟล์จาก CubeIDE เดิม ไม่ใช่ driver เกมที่เขียนเพิ่ม
Core/Src/main.c         เชื่อม Board → Game → View → Board
Tests/test_game.c       ทดสอบบน PC ด้วยเวลาและอินพุตจำลอง
Makefile                คำสั่ง host test/demo (แยกจาก CubeIDE build)
docs/PROGRESS.md        รายงานความคืบหน้าและข้อจำกัด
docs/host_demo.txt      ตัวอย่างผลจำลองที่สร้างจากโค้ดจริง
```

Application ไม่ include `stm32f4xx.h` และไม่อ่าน register ส่วน Drivers ใช้ header นี้ควบคุม register โดยตรง ไม่มี HAL calls ในโค้ดเกมที่เพิ่ม

## Pin map และปุ่มควบคุม

| อุปกรณ์ | ขา MCU | การใช้งาน |
|---|---|---|
| START | PA10 / EXTI10 | เริ่มรอบใหม่ |
| POUR | PB3 / EXTI3 | กดค้างเพื่อเทสาร แล้วปล่อยเพื่อยืนยัน |
| SKILL | PB4 / EXTI4 | กดในช่วง `#` ของ skill check |
| CANCEL | PB5 / EXTI5 | ยกเลิกรอบปัจจุบันและนับเป็น fail |
| Potentiometer | PA4 / ADC1 channel 4 | ควบคุม pointer ในขั้นอุณหภูมิ |
| LED Blue | PA5 | กำลังเล่น |
| LED Red | PA6 | fail หรือ input queue overflow |
| LED Yellow | PA7 | cue ช่วง skill check |
| LED Green | PB6 | success |
| Shock sensor HW-513 | PC2 / EXTI2 (CN7-35) | นับขอบสัญญาณเพื่อประเมินการสั่น |
| Buzzer HW-512 | PC3 (CN7-37) | ส่งเสียง cue ก่อน skill check |
| UART2 TX/RX | PA2/PA3, AF7 | ST-LINK Virtual COM, 115200 8N1 |

การต่อเพิ่ม: HW-513 ขา S → PC2, ขากลาง (+) → 3V3 (CN7-16), ขา − → GND (CN7-20); HW-512 ขา S → PC3, ขากลางไม่ต่อ, ขา − → GND (CN7-20) ร่วมกันกับ sensor

ปุ่มตั้งเป็น input pull-up และถือว่า active-low (`BOARD_ACTIVE_LOW=1U`) หาก shield ต่อ polarity ตรงข้ามให้แก้ macro ใน `Drivers/Board/Src/board.c` หลังตรวจวงจรจริง PB3 อาจแชร์กับ trace/SWO ของ debugger; driver ปิด DBGMCU/ITM/TPI trace แล้ว แต่บน Nucleo ให้ตรวจ solder bridge `SB15 (SWO)` ด้วย และเปิดเป็น OFF หากต้องการแยก PB3 จากวงจร SWO

## ทดสอบโดยไม่ใช้บอร์ด

จาก directory ของโปรเจ็ค (ต้องมี C compiler และ make):

```sh
make test
make demo
```

`make demo` เรียกการเล่นอัตโนมัติและพิมพ์ภาพแต่ละช่วง ไม่รับปุ่มหรือ potentiometer จริง ผล test คือหลักฐานของ logic เท่านั้น

เปิด [รายงานความคืบหน้า](docs/PROGRESS.md) เพื่อดูข้อความที่ส่งอาจารย์ได้

## การเชื่อม Driver และการทดสอบบอร์ด

- `Board_Init()` ตั้งค่า register และคืน true บน target STM32F411xE; host build จะใช้ stub เพื่อทดสอบ Application และ main จะหยุดรอเมื่อคอมไพล์ host โดยตั้งใจ
- `Board_NextSample()` ส่ง snapshot ที่มีเวลา ms, event ปุ่ม, ADC และ adc_valid ตามลำดับเวลา ห้ามเรียก Game จาก ISR
- ส่ง tick/information อย่างน้อยทุก 10 ms แม้ไม่มีการกดปุ่ม ตัวเกมไม่มี delay และไม่รอ UART/ADC
- Driver normalize polarity และ debounce 25 ms; เก็บ timestamp ของ edge ที่ยืนยันแล้ว อย่าใช้เวลารับส่ง UART เป็นเวลาตัดสินปุ่ม
- การประมวลผล progress ใช้ sample ของช่วงเวลาล่าสุด จึงเป็นการประมาณเชิงเวลา 10 ms; ต้องทดสอบ latency จริงโดยเฉพาะ skill check
- `Board_TryWrite()` ต้อง copy ข้อมูลเข้าคิวก่อนคืน true, ไม่ block, และไม่เก็บ pointer ไปยัง frame ที่ main จะเขียนทับ
- หน้าจอเต็มจะวาดใหม่เมื่อตัวเกมเปลี่ยน state เท่านั้น ระหว่างเทจะเขียนทับเฉพาะแถวปริมาณทุก 50 ms; ระหว่างกวน/ให้ความร้อนจะอัปเดตเฉพาะแถว progress, zone, pointer และ skill status ทุก 50 ms หน้ารอและหน้าผลไม่มีการส่งเฟรมซ้ำ
- ในขั้น HEAT zone จะสุ่มเป้าหมายใหม่ทุก 1–2 s แล้วเลื่อนเข้าหาเป้าหมายด้วยความเร็วคงที่ ไม่กระโดดข้ามหน้าจอ ส่วน pointer จาก potentiometer ใช้ fixed-point slew rate และกลับทิศ ADC ให้ตรงกับการหมุนจริง; ขณะ pointer อยู่ใน zone progress เพิ่มที่ 2 เท่าของเวลา
- `Board_SetIndicators()` ควบคุม LED สี่ดวงตาม playing/success/failure/cue; `Board_SetBuzzer()` ขับ PC3 แบบ active-high
- ก่อนแสดง skill check จะเปิด buzzer 180 ms แล้วเว้นช่วงเงียบจนเริ่มแสดง pointer ประมาณ 700 ms หลัง cue เริ่ม
- HW-513 ใช้ EXTI2 ที่ PC2; driver นับขอบ active ในหน้าต่างล่าสุด 500 ms เป็นระดับ 0–4 ขีดใน terminal ค่านี้เป็นระดับจากความถี่ pulse ไม่ใช่ค่าความเร่งที่ calibrate แล้ว
- ระหว่างกวน progress เพิ่มตามระดับการสั่น; เมื่อไม่มี pulse จะค่อย ๆ ลดที่ 10% ของอัตราเวลา และมี timeout 60 s กันกรณี sensor ไม่ส่งสัญญาณ
- UART TX และ ADC ใช้ interrupt; EXTI ใช้ 5 lines (ปุ่ม 4 และ shock sensor 1); TIM2 เป็น Additional Peripheral และสร้าง tick 1 ms โดยตั้ง `PSC=0`, `ARR=15999` (ต้องไม่ปล่อย ARR เป็นศูนย์ เพราะ timer จะไม่เดิน)

ก่อน flash ให้ตรวจว่าการต่อปุ่มเป็น active-low, potentiometer มีปลายอยู่ที่ 3.3 V/GND และ cursor ต่อ PA4, shield ไม่ได้ใช้ PA2/PA3 ซ้ำกับ UART เฟิร์มแวร์ใช้ ANSI cursor positioning และสี; หน้าจอเต็มจะล้างเฉพาะตอน state เปลี่ยน แล้วเขียนทับแถวที่กำลังเคลื่อนไหว จึงควรใช้ terminal ที่รองรับ ANSI/VT100 เต็มรูปแบบ

ใช้ iTerm2 ผ่าน `screen`: Disconnect โปรแกรม serial อื่นก่อน เพราะพอร์ตเปิดพร้อมกันไม่ได้ จากนั้นตรวจชื่อพอร์ตด้วย `ls /dev/cu.usbmodem*` แล้วรัน `screen -fn /dev/cu.usbmodem11103 115200,cs8,-ixon,-ixoff` (แทนชื่อพอร์ตให้ตรงกับเครื่อง) คำสั่งนี้ใช้ 115200 8N1, ปิด software flow control และเปิด VT100/ANSI terminal emulation ออกจาก `screen` ด้วย `Ctrl-A` แล้วกด `Ctrl-\\` และยืนยัน `y`

## CubeIDE

เพิ่ม Application source path และ include paths ของ Application/Board ใน `.cproject` ทั้ง Debug/Release แล้ว และแก้ build path ให้ชี้ `chem_mixing_game/Debug` หรือ `chem_mixing_game/Release` รวมถึง launch configuration ให้ดาวน์โหลด `Debug/chem_mixing_game.elf` ให้ Refresh โปรเจ็คและให้ IDE สร้าง managed makefiles ใหม่ จากนั้นเลือกชื่อโปรเจ็คปัจจุบันและ Build ใหม่ อย่าใช้ไฟล์/ELF เก่าใน `Debug/` เป็นหลักฐานว่าเฟิร์มแวร์ใหม่นี้ build แล้ว

ทดสอบ cross-compile และ full firmware link ด้วย ARM GCC แล้ว แต่ยังไม่ได้ flash หรือทดสอบการตอบสนองกับบอร์ดจริง อย่า regenerate จาก `.ioc` เก่าโดยไม่สำรองงาน เพราะอาจทับ main หรือ configuration

## MISRA-C

ใช้ขนาดข้อมูลแน่นอน, ขอบเขต buffer, จำนวนเต็ม และ static storage เป็นหลัก แต่ยังไม่ได้ตรวจ MISRA-C check sheet รวมถึง `snprintf`, compound literal, PRNG unsigned shifts/wrap และโค้ด vendor จึงไม่อ้างว่า MISRA compliant
# chem_mixing_game
