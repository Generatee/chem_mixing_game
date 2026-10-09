# ความคืบหน้าโครงงาน Chemical Mixing Challenge

อัปเดต 8 ตุลาคม 2026 — ระยะ: recipe runner, รูปแบบขั้น, TITRATE แบบกดค้าง และ RGB PWM

## ข้อความสำหรับรายงานอาจารย์

> ปรับเกมจาก state machine ที่กำหนดลำดับตายตัวเป็นตัวอ่านสูตรแบบ data-driven รองรับได้สูงสุด 6 ขั้น และแยก Application ออกจาก register-level Board Drivers ชัดเจน เพิ่มรูปแบบ POUR/STIR/HEAT และขั้น TITRATE พร้อมโมเดล pH แบบ integer/pure function, เพิ่มหน้าจอ checklist และเพิ่ม RGB LED ผ่าน TIM3 PWM 3 ช่อง เฟิร์มแวร์ cross-compile/link ผ่าน และ host tests ผ่าน; ขั้นต่อไปคือ flash และตรวจการต่อสาย/ขั้ว RGB กับบอร์ดจริง

## สิ่งที่ทำเสร็จ

| ส่วน | ความคืบหน้า |
|---|---|
| Recipe runner | `Game_Update()` dispatch ขั้นปัจจุบันผ่าน `switch`; handler คืน RUNNING/DONE/FAILED; รองรับสูงสุด 6 ขั้นและ step type ซ้ำในสูตรเดียว |
| สูตร | Azure: POUR A → POUR B → STIR NORMAL → HEAT SMOOTH; Amber: POUR A → STIR REVERSE → POUR B หนืด → HEAT DART; Jade: POUR A → TITRATE → STIR NORMAL; Violet: POUR A → TITRATE → HEAT FAST → STIR DOUBLE |
| ชื่อสาร | คงรหัสสูตรเดิม แต่หน้าจอระบุ Azure = สารละลายคอปเปอร์(II)ซัลเฟต (A น้ำ, B คอปเปอร์(II)ซัลเฟต), Amber = สารละลายกลีเซอรอล (A น้ำ, B กลีเซอรอล), Jade = สารละลาย NaCl (A HCl, titrant NaOH), Violet = สารละลาย KCl (A HCl, titrant KOH); ไม่เปลี่ยนค่าหรือขั้นเกม |
| POUR | แต่ละ step กำหนดสาร, flow mg/ms และ target nominal; สุ่ม target ±20%; flow สารหนืด 4 mg/ms; แถบ Phase 1 แสดง `#` และ marker เป้าหมาย `|` |
| STIR | NORMAL, REVERSE และ DOUBLE ทุกแบบมี buzzer/LED เหลืองเตือนก่อน skill check; DOUBLE ต้องกดโดนสองโซนใน sweep เดียวและโซนแรกหายทันทีเมื่อกดโดน; เว้น zone 13 ช่องจากฝั่งเริ่ม pointer (NORMAL เว้นซ้าย, REVERSE เว้นขวา); มี skill checks ขั้นต่ำ 3 ครั้งและสุ่มต่อขณะ progress ยังไม่เต็ม; คะแนนหารด้วยจำนวน check ที่เกิดจริง; shock sensor PC2 เป็นอินพุตจำลองการคน |
| HEAT | SMOOTH แบบเดิม, DART หยุดแล้วพุ่งย้าย zone และลด progress ใน zone จาก 2 เป็น 1.75 หน่วย/ms; FAST จูนเป็น 60 ช่อง/s, เปลี่ยนเป้าหมายทุก 1.1–1.6 s, zone กว้าง 11 ช่อง และผ่อนผัน 0.5 s; potentiometer ยังควบคุม pointer แบบ smooth และกลับทิศตามการติดตั้งเดิม |
| TITRATE | ใช้ centi-mL; endpoint สุ่มเป็นจำนวนเต็ม 6–10 mL ใช้เวลากดค้างประมาณ 3–5 s; PB3 POUR เติมสารจำลอง 0.20 mL ทุก 100 ms และหยุดเมื่อปล่อย; PB4 SKILL ยืนยัน; shock เร่งให้สีวาบบน RGB หรี่ลง; ไม่ใช้ pot ในขั้นนี้; ไม่มีเวลาจำกัด; fail เมื่อยืนยันก่อน endpoint หรือเกิน 5 หยดหลัง endpoint |
| pH/indicator | ตาราง titration 20 จุดพร้อม integer interpolation; `Game_TitratePh100()` และ `Game_TitrateIndicatorForPh100()` เป็น pure functions; แบ่งใส/ชมพูอ่อน/ชมพูเข้มและจำลอง transient pink flash; หลัง endpoint ใช้สเกลปริมาตรส่วนเกินคงที่เพื่อให้เกินหนึ่งหยดยังเป็นชมพูอ่อนและเขย่าแล้วสีวาบจางได้ |
| Scoring | ทุกขั้นเก็บ 0–1000; คะแนนรอบสำเร็จเป็นค่าเฉลี่ยคะแนนขั้น; รอบ fail/cancel ได้ 0; high score/stats เก็บขณะยังจ่ายไฟ |
| UI/UART | Dashboard วาด checklist สูตร; main redraw เมื่อ state หรือ step เปลี่ยน; live frame สำหรับ POUR/STIR/HEAT/TITRATE ไม่เกิน 483 bytes ตาม assertions ใน host tests; TITRATE ซ่อนปริมาตร/เป้าหมาย/progress และแสดงเพียงคำสั่งกับระดับการเขย่าเพื่อให้ใช้ RGB LED ตัดสิน |
| RGB output | RGB แสดงสีเฉพาะ TITRATE; state อื่นและผลลัพธ์ดับทั้งหมด โดย LED บนบอร์ดแสดงสถานะการเล่น/cue/สำเร็จ/แพ้; Application ส่ง `GameOutput` ให้ main; driver ใช้ TIM3_CH1/2/3 บน PC6/7/8, AF2, ประมาณ 1 kHz, duty 0–1000; TIM2 ยังเป็นฐานเวลาเดิม; default macro เป็น common cathode และรองรับ common anode |
| Existing hardware | ปุ่ม PA10/PB3/PB4/PB5 ใช้ EXTI; LEDs PA5/PA6/PA7/PB6; potentiometer PA4/ADC interrupt; shock PC2/EXTI; buzzer PC3; UART2 PA2/PA3 interrupt |

## Pin map เพิ่ม RGB

| สี/สัญญาณ | MCU pin | Nucleo-F411RE header |
|---|---|---|
| R | PC6 / TIM3_CH1 AF2 | CN10-4 |
| G | PC7 / TIM3_CH2 AF2 | CN10-19 (Arduino D9 คือ CN5-2) |
| B | PC8 / TIM3_CH3 AF2 | CN10-2 |
| Common cathode | GND | เช่น CN10-20 |
| Common anode | +3V3 | เช่น CN7-16 |

Pin map นี้อิงตาราง ST morpho connector ของ NUCLEO-F411RE ใน [UM1724](https://www.st.com/resource/en/user_manual/dm00105823.pdf); PC6/PC7/PC8 เป็น TIM3 CH1/CH2/CH3 ที่ AF2 ตาม [STM32F411 datasheet DS10314](https://www.st.com/content/ccc/resource/technical/document/datasheet/b3/a5/46/3b/b4/e5/4c/85/DM00115249.pdf/files/DM00115249.pdf/jcr%3Acontent/translations/en.DM00115249.pdf)

`BOARD_RGB_COMMON_ANODE` อยู่ใน `Drivers/Board/Inc/board.h` (ค่าเริ่มต้น `0U`); เปลี่ยนเป็น `1U` ถ้า common pin เป็น VCC. โมดูลจริงยังไม่ได้ยืนยันว่าเป็น common cathode/anode หรือมี resistor บนแผงหรือไม่. ถ้าเป็น bare RGB LED ให้ใส่ 220–330 Ω แยกในสาย R/G/B; ถ้ามี resistor บน module แล้วไม่ต้องซ้ำ. PC7 ยังเป็น D9 จึงต้องตรวจ shield ที่เสียบอยู่ก่อนต่อสายจริง.

## หลักฐานการตรวจสอบ

- `make test` ผ่าน: เล่นจบครบ Azure/Amber/Jade/Violet, เช็คค่าเฉลี่ยคะแนน, target POUR สุ่มในช่วง ±20%, STIR ขั้นต่ำ 3 checks และ check ครั้งที่ 4 พร้อมคะแนนตามจำนวนจริง รวม zone ของ NORMAL/REVERSE ที่ไม่ชิดฝั่งเริ่ม pointer, HEAT FAST ที่ตาม zone ช้า 200 ms ใน 16 รอบสุ่ม, CANCEL ทุกขั้น, TITRATE กดค้างถึง endpoint/เกินหนึ่งหยด/เกินหกหยด/ยืนยันก่อนถึง/พักนานเกิน 90 วินาที/ADC ไม่เติมปริมาตร/เขย่าช่วยให้ RGB จาง, monotonic/ชันรอบ endpoint และ UI ที่ไม่เผย progress
- ตรวจ UART live frames สำหรับ POUR/STIR/HEAT/TITRATE ให้อยู่ภายใน 483 bytes
- ARM GCC cross-compile/link ผ่าน STM32CubeIDE Debug build หลังปรับ TITRATE เป็นแบบกดค้าง
- Host tests ทดสอบ logic/UI ไม่ได้จำลอง timing jitter, current draw, RGB polarity, UART terminal จริง หรือ response ของ sensor บนบอร์ด
- ยังไม่ได้ flash และตรวจการทำงานจริง; ยังไม่มีหลักฐานยืนยันการชนกับ shield ทางกายภาพ

## ค่าจำลองที่ตั้งไว้

- Pour timeout 10 s ต่อ step; target ผิดเกิน 50% ถือว่า fail
- Stir ต้องสะสม progress 30 s และทำ skill checks อย่างน้อย 3 ครั้ง; ยังสุ่ม check ต่อระหว่าง progress ไม่เต็ม; มี timeout 60 s; การสั่นสะสมงาน, ช่วงเงียบลดช้า
- Heat progress เพิ่ม 2 เท่าขณะ pointer อยู่ใน zone; ผ่อนผัน 300 ms หลัง zone ย้าย; timeout 45 s
- Titrate: endpoint 6–10 mL แบบไม่เปิดเผย, PB3 กดค้างเพิ่ม 0.20 mL ทุก 100 ms, เกิน 5 หยด fail, ไม่จำกัดเวลา; ลดปริมาตรจุดยุติให้ช่วงกดค้างสั้นลงโดยไม่เปลี่ยนอัตราหยด
- คะแนนต่อ step เป็น provisional game balance ไม่ใช่เกณฑ์วัดทางเคมี; TITRATE คิดจากความแม่นยำโดยไม่ใช้เวลา ส่วน HEAT ยังมีโบนัสเวลา

## ขั้นตอนถัดไปบนบอร์ดจริง

1. ตรวจชนิด RGB module (common cathode/anode และมี resistor บนแผงหรือไม่) ก่อนจ่ายไฟ แล้วตั้ง `BOARD_RGB_COMMON_ANODE` ให้ตรง
2. ต่อ R/G/B ไป PC6/PC7/PC8 และตรวจ shield ว่าไม่ได้ใช้ PC7/D9 หรือ header CN10-19 อยู่
3. Flash `Debug/chem_mixing_game.elf`; ทดสอบลำดับสูตร, ปุ่ม/EXTI, pot/ADC, shake/buzzer และสี/ความสว่าง RGB
4. จูน flow, timing, noise/debounce, endpoint curve, progress และคะแนนจากการทดลองจริง
5. ขอ MISRA-C check sheet 22 rules จากผู้สอน/วิทยากรและตรวจโค้ดตามเอกสารนั้น; ยังไม่อ้างว่า compliant

## ข้อจำกัด

Endpoint/pH/สีเป็น simulation จาก lookup table; ไม่ได้วัดสารจริง. Target build ผ่าน แต่การเดินสายและการทำงานกับ Nucleo/shield/module จริงยังต้องยืนยัน. คะแนนและเวลาทั้งหมดเป็นค่าตั้งต้นสำหรับ play-test.
