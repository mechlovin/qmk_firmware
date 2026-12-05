# handwired/st7789_macropad

Núm xoay macro dùng STM32F103C8 (Blue Pill). Phần cứng gồm màn TFT 2" ST7789V3 (240×320), một encoder EC11 có nút nhấn, và một nút đơn. Firmware là QMK + Quantum Painter.

Màn nối vào PB4–PB9. PB8/PB9 không có SPI phần cứng nên dùng SPI mềm (`soft_spi_master.c`) thay cho driver SPI của QMK.

## Nối dây

| Linh kiện | Chân | STM32F103 |
|---|---|---|
| Màn | BLK | PB4 |
| | CS | PB5 |
| | DC | PB6 |
| | RES | PB7 |
| | SDA | PB8 (MOSI, SPI mềm) |
| | SCL | PB9 (SCK, SPI mềm) |
| | VCC / GND | 3V3 (hoặc 5V nếu module có ổn áp) / GND |
| Encoder EC11 | A | PB3 |
| | B | PA15 |
| | C (chân chung) | GND |
| Nút trên encoder | tín hiệu | **PA10** |
| Nút đơn | tín hiệu | **PA9** |

- **Không dùng PA11/PA12 cho nút.** Đó là chân USB D−/D+ của STM32F103, không đổi sang chân khác được. Nối nút vào đó thì USB không chạy: mỗi lần bấm là kéo đường dữ liệu xuống GND. PA10 và PA9 nằm ngay cạnh PA11 trên hàng chân Blue Pill. Nếu module cắm thẳng vào hàng chân, hai chân nút sẽ trúng PA11/PA12: bẻ hoặc cắt hai chân đó rồi nối dây sang PA10/PA9.
- Chân còn lại của mỗi nút nối GND. Firmware bật điện trở kéo lên bên trong và coi mức thấp là đang nhấn, nên nút phải đóng xuống GND. Nếu encoder và nút nằm chung bo với màn thì chân chung thường đã nối GND sẵn, chỉ cần nối chân tín hiệu. Bo có điện trở kéo lên riêng thì cấp 3V3 cho chúng, không cấp 5V.
- Muốn dùng chân khác thì sửa `matrix_pins.direct` trong `keyboard.json`. Chân còn trống: A0–A8, B0, B1, B10–B15.
- PB3, PA15 và PB4 lúc reset là chân JTAG. Board `STM32_F103_STM32DUINO` của QMK tắt JTAG (vẫn giữ SWD), nên các chân này dùng được.
- **Cảnh báo 5V:** nếu cắm module thẳng vào hàng chân Blue Pill thì chân VCC của module có thể rơi vào chân 5V ngay sau PB9. Chỉ cắm thẳng khi mặt sau module có IC ổn áp 3,3 V (thường ghi 662K).

## Cách dùng

Bấm nhanh nút đơn để chuyển sang chế độ kế tiếp. Giữ nút đơn để vào lớp FN.

| Chế độ | Xoay trái | Nhấn núm | Xoay phải |
|---|---|---|---|
| VOLUME | Giảm âm lượng | Tắt tiếng | Tăng âm lượng |
| MEDIA | Bài trước | Phát/Dừng | Bài sau |
| SCROLL | Cuộn lên | Click chuột giữa | Cuộn xuống |
| EDIT | Undo (Ctrl+Z) | Lưu (Ctrl+S) | Redo (Ctrl+Y) |
| FN (giữ nút) | Chế độ trước | **Vào bootloader** | Chế độ sau |

Bố cục màn hình, từ trên xuống:

- tên chế độ trên nền màu của chế độ;
- vòng 20 chấm, chấm sáng nhích một nấc mỗi lần xoay;
- vòng tròn giữa ghi việc của nút nhấn núm, sáng lên khi đang nhấn;
- việc của xoay trái và xoay phải;
- hàng chấm chỉ chế độ đang chọn.

Sau `LCD_TIMEOUT` (30 s) không đụng tới thì màn và đèn nền tắt. Xoay hoặc bấm bất kỳ là sáng lại.

Xem trước giao diện: [preview.png](../../../tests/ui_preview/preview.png). Ảnh này tạo bằng `bash tests/ui_preview/run.sh` trong thư mục `qmk`, chạy trên Linux/WSL.

## Hiện lời bài hát

Mechlovin Configurator có tab **Màn hình** (Display) cho bàn phím mà file JSON khai báo `"display": { "channel": 32 }`. Tab này phát một video YouTube, lấy lời có mốc thời gian từ LRCLIB, rồi gửi lời xuống màn. Khi đó màn chuyển sang chế độ lời bài hát:

- trên cùng là tên bài và ca sĩ, dưới đó là thanh tiến trình theo màu của chế độ đang chọn;
- giữa màn có ba dòng: dòng trước (mờ), dòng đang hát (sáng), dòng sau (mờ);
- dưới cùng là tên chế độ và thời gian, ví dụ `0:42 / 3:15`.

Núm và nút vẫn dùng bình thường. Bàn phím tự chạy đồng hồ của bài và tự chuyển dòng đúng lúc. Web chỉ gửi lại đồng hồ khoảng 2 s một lần, và mỗi khi tua hoặc dừng. Màn không tự tắt khi bài đang phát. Màn quay về giao diện thường khi rời tab Màn hình, hoặc khi 15 s không nhận được lệnh nào từ web.

Xem trước: [lyrics_preview.png](../../../tests/lyrics_sim/lyrics_preview.png), tạo bằng `bash tests/lyrics_sim/run.sh`. Giao thức nằm trong `lyrics.h`: các lệnh đi qua VIA custom value kênh `0x20`, còn report `0x17` là bàn phím tự gửi lên để xin dòng tiếp theo.

## Build

Cần QMK MSYS (mặc định `C:\QMK_MSYS`) và một bản QMK firmware (mặc định `E:\Firmware\qmk_upstream`).

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
```

Script chép bàn phím vào `<QMK>\keyboards\handwired\st7789_macropad`, biên dịch, rồi đặt `handwired_st7789_macropad_default.bin` cạnh `build.ps1`. Nếu đường dẫn khác thì thêm `-QmkHome ... -QmkMsys ...`. Luôn sửa file ở đây, vì bản bên trong QMK bị ghi đè mỗi lần build.

Kích thước: khoảng 47 KB trên 56 KB flash còn trống sau bootloader. RAM tĩnh khoảng 17 KB trên 20 KB, trong đó 8,4 KB là bộ đệm lời bài hát. Còn lại 3 KB heap.

## Nạp firmware

1. **Lần đầu:** nạp bootloader stm32duino (`generic_boot20_pc13.bin`) bằng ST-Link, hoặc bằng USB-UART khi BOOT0 = 1. USB-UART cũng nối vào PA9/PA10, nên đừng bấm hai nút trong lúc nạp.
2. **Chạy lệnh nạp trước.** Dùng QMK Toolbox (bật Auto-Flash), hoặc lệnh dưới. `-w` làm dfu-util đợi tới khi mạch vào bootloader.

   ```powershell
   C:\QMK_MSYS\mingw64\bin\dfu-util.exe -w -d 1eaf:0003 -a 2 -R -D handwired_st7789_macropad_default.bin
   ```

3. **Rồi đưa mạch vào bootloader**, bằng một trong các cách:
   - giữ nút đơn rồi nhấn núm (FN + BOOT);
   - bấm nút reset trên Blue Pill, hoặc rút ra cắm lại USB. Cách này dùng được cả khi firmware hỏng;
   - giữ núm nhấn xuống trong lúc cắm USB (Bootmagic). Cách này đồng thời đặt lại EEPROM của QMK.

Bootloader stm32duino chỉ đợi nạp một lúc ngắn sau mỗi lần reset rồi chạy firmware. QMK vào bootloader cũng bằng cách reset. Vì vậy lệnh nạp phải chờ sẵn: chạy lệnh sau khi bootloader đã thoát thì không bắt kịp.

Lưu ý:

- Nhiều Blue Pill lắp R10 = 10 kΩ ở chân D+ (đúng ra là 1,5 kΩ), nên một số máy không nhận USB. Thay R10, hoặc hàn thêm 1,8 kΩ từ PA12 lên 3V3.
- Trong lúc bootloader chạy, đèn nền có thể sáng với hình nhiễu. Firmware lên sẽ xoá màn.

**VIA và EEPROM.** Keymap mặc định bật VIA (`keymaps/default/rules.mk`). Vì vậy keymap được lưu trong EEPROM và sửa được bằng VIA hoặc Mechlovin Configurator. Cần biết hai điều:

- QMK đánh dấu EEPROM của VIA bằng ngày build. Lần đầu chạy một bản build từ ngày khác, keymap trở về bản mặc định trong `keymap.c`, mất các phím đã đổi trên web. Lần nạp bản có VIA đầu tiên cũng vậy.
- Nếu sửa `keymap.c` rồi nạp bản build trong cùng ngày, bàn phím vẫn dùng keymap cũ trong EEPROM. Muốn nhận keymap mới thì đặt lại EEPROM: giữ núm nhấn xuống trong lúc cắm USB (Bootmagic), hoặc dùng nút Reset ở tab Keymap của configurator.

## Tuỳ chỉnh

**Hành vi encoder:**

| Muốn | Sửa |
|---|---|
| Xoay bị ngược chiều | Đổi chỗ `pin_a` và `pin_b` trong `keyboard.json` |
| Hai nấc mới nhích một bước | Thêm `"resolution": 2` vào encoder trong `keyboard.json` |

**`config.h`:**

| Muốn | Sửa |
|---|---|
| Xoay màn | `LCD_ROTATION`. Giao diện tự xếp lại cho màn ngang |
| Màu âm bản (đen thành trắng) | Bỏ comment `LCD_INVERT_OFF` |
| Đỏ và xanh dương bị đảo | Bỏ comment `LCD_BGR` |
| Hình nhiễu, sọc khi dây dài | Bỏ comment `SOFT_SPI_DELAY_NOPS`, thử lần lượt 2, 4, 8… |
| Thời gian tắt màn | `LCD_TIMEOUT` (ms, 0 = không tắt) |
| Màn cỡ khác | `LCD_WIDTH`, `LCD_HEIGHT`, `LCD_OFFSET_X/Y` (có bảng cỡ phổ biến trong file) |
| Kênh VIA của chế độ lời bài hát | `LYRICS_VIA_CHANNEL`. Phải trùng với `display.channel` trong file JSON của configurator |

**Chế độ** nằm trong `keymaps/default/keymap.c`, chia ba bảng cùng thứ tự:

- `keymaps`: nút nhấn núm và nút đơn;
- `encoder_map`: xoay trái và xoay phải;
- `screens`: tên, màu (hue, sat, val) và chữ hiển thị.

Muốn thêm chế độ thì thêm một layer trước `_FN` trong `enum layers`, rồi thêm một dòng vào cả ba bảng.

## Kỹ thuật

- `rules.mk` dùng `override SPI_DRIVER_REQUIRED := no`. Nhờ vậy QMK không bật SPI HAL của ChibiOS và không biên dịch `spi_master.c` phần cứng. `soft_spi_master.c` cung cấp đúng bộ hàm `spi_*` mà Quantum Painter gọi.
- Trên STM32, driver ghi thẳng thanh ghi `BSRR`, mỗi bit 2 lệnh ghi. SCK ước tính khoảng 6 MHz ở 72 MHz (chưa đo trên mạch).
- `ui.c` chỉ vẽ lại phần thay đổi. Lượng dữ liệu đẩy qua bus đếm được bằng `tests/ui_preview`; thời gian tính ở 6 MHz:

| Thao tác | Dữ liệu | Thời gian |
|---|---|---|
| Khởi động (xoá màn + vẽ đủ) | khoảng 240 KB | ~0,3 s |
| Xoay một nấc | 1,6 KB | ~2 ms |
| Nhấn / thả núm | 31 / 40 KB | ~41 / 53 ms |
| Đổi chế độ hoặc vào FN | khoảng 60 KB | ~80 ms |

- Chế độ lời bài hát (`lyrics.c`):
  - Mỗi dòng là ảnh 232×48, 2 bit mỗi điểm ảnh (4 mức sáng để chữ mịn). Web vẽ chữ, nén PackBits rồi gửi xuống, nên tiếng Việt hay chữ gì cũng hiện được mà firmware không cần font.
  - Bàn phím giữ tối đa 8 dòng đã nén trong 8,4 KB. Nó tự xin trước 3 dòng sắp tới, và khi hết chỗ thì bỏ dòng cũ.
  - Một dòng chữ thường chỉ khoảng 600 byte sau khi nén, gửi qua khoảng 25 report.
  - Đổi dòng đẩy khoảng 67 KB qua bus, chia ra 3 lượt housekeeping, tổng ~89 ms. Lượt dài nhất ~43 ms, nên núm vẫn nhạy.
- Kiểm tra trên PC (Linux/WSL, chạy trong thư mục `qmk`):
  - `tests/soft_spi_sim/run.sh` giả lập SPI slave, kiểm tra cả 4 mode;
  - `tests/ui_preview/run.sh` vẽ giao diện bằng mã Quantum Painter thật, và kiểm tra mọi lần vẽ từng phần ra kết quả giống hệt vẽ lại toàn bộ;
  - `tests/lyrics_sim/run.sh` chạy `lyrics.c` thật trên màn giả. Nó kiểm tra giao thức, phát hết một bài, tua, dừng, đổi chế độ, dòng không nén được, web mất kết nối và màn ngang.
