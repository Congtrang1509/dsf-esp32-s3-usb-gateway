# DSF ESP32-S3 USB Gateway

Firmware dành cho board **ESP32-S3-WROOM-1-N16R8** có hai cổng USB như ảnh:

- Cổng **USB&OTG**: cắm cảm biến USB.
- Cổng **USB-to-serial CH343P**: nạp firmware, xem log và cấp nguồn thử nghiệm.

Firmware thực hiện đồng thời:

1. ESP32-S3 làm USB Host cho cảm biến CDC/CH34x/CP210x/FTDI, nối trực tiếp
   hoặc qua **một tầng USB hub có nguồn riêng**.
2. Gửi Modbus RTU FC03 mỗi 2 giây, `9600 8N1`, địa chỉ mặc định `0x01`.
3. Đọc được cả hai bản đồ thanh ghi:
   - bản liền: `0x0000` với 7 hoặc 8 thanh ghi;
   - JXBS-3001 chuẩn: `0x0000` với 4 thanh ghi (ẩm/nhiệt/EC/pH) và
     `0x001E` với 3 thanh ghi (N/P/K), sau đó ghép thành một lần đo.
4. Phát JSON bằng BLE Nordic UART, đúng profile Sensor App đang hỗ trợ.
5. Lưu mẫu khi chỉ số thay đổi đủ lớn và ổn định; nếu cảm biến ổn định, vẫn có
   một mẫu dự phòng mỗi 30 phút.
6. Giữ mẫu trong flash khi mất mạng và tự gửi bù theo thứ tự khi
   Wi-Fi/Internet trở lại.
7. Đọc thêm SHT40 I²C để ghi nhiệt độ và độ ẩm không khí trong tán cây, độc lập
   với các chỉ số đất từ cảm biến USB.
8. Đọc DS18B20 riêng trên GPIO18 để ghi nhiệt độ bề mặt cành.

Với cảm biến đất đang hỗ trợ, thanh ghi đầu tiên là nhiệt độ đất có dấu (0,1 °C),
thanh ghi thứ hai là độ ẩm đất (0,1%). Gateway phát hai giá trị này lần lượt
thành `temperature` và `moisture`. SHT40 đo **không khí trong tán cây**, không
đo nhiệt độ bề mặt cành; số đo xuất hiện thành `airTemperature` và `airHumidity`
khi đầu dò SHT40 được nhận. Nhiệt độ bề mặt cành là số đo riêng từ DS18B20,
được gửi thành `branchTemperature`.

## 1. Phần mềm cần cài

- Visual Studio Code
- Extension **Espressif IDF**
- ESP-IDF 5.4 trở lên
- Cáp USB-C có truyền dữ liệu

Không dùng Arduino IDE cho bản này. USB Host CDC cùng nhiều driver USB-UART
được hỗ trợ chính thức và ổn định hơn trong ESP-IDF.

## 2. Cấu hình lần đầu (provisioning)

Không cần sửa Wi-Fi hoặc API key trong mã nguồn. Một firmware dùng được cho
nhiều thiết bị.

Sau lần nạp đầu tiên, gateway sẽ phát một mạng Wi-Fi cấu hình:

```text
DURIAN-SMART-SENSOR
```

Nếu thiết bị có tem QR do Admin Durian Smart Farm phát hành:

1. Quét QR, đăng nhập và nhận thiết bị vào vườn.
2. Kết nối điện thoại vào Wi-Fi `DURIAN-SMART-SENSOR`.
3. Quay lại màn hình hướng dẫn và bấm **Mở cấu hình Wi-Fi**.
4. API key sẽ được điền tự động. Chỉ cần nhập tên và mật khẩu Wi-Fi của vườn,
   rồi nhấn **Lưu và kết nối**.

Nếu cấu hình thủ công:

1. Kết nối vào Wi-Fi `DURIAN-SMART-SENSOR`.
2. Nếu điện thoại báo mạng không có Internet, chọn vẫn duy trì kết nối.
3. Mở trình duyệt và vào:

```text
http://192.168.4.1
```

4. Nhập tên và mật khẩu Wi-Fi của vườn.
5. Nhập API key của thiết bị trong trang **Cài đặt → Thiết bị cảm biến**
   của Durian Smart Farm.
6. Nhấn **Lưu và kết nối**.

ESP32 sẽ lưu thông tin vào bộ nhớ NVS rồi tự khởi động lại. Từ lần sau, nó
tự kết nối Wi-Fi và gửi dữ liệu.

### Cấu hình lại ngoài vườn bằng điện thoại

Khi gateway đang chạy, giữ nút **BOOT khoảng 5 giây rồi thả ra**. Firmware chỉ
đọc nút khi ứng dụng đang chạy, chờ bạn thả nút rồi mới khởi động lại; không
nhấn **RST** và không giữ **BOOT** qua lúc khởi động. Sau khi gateway phát lại
Wi-Fi `DURIAN-SMART-SENSOR`, dùng điện thoại kết nối và mở
`http://192.168.4.1` để nhập Wi-Fi mới. Thao tác này không xóa API key hoặc hàng
đợi mẫu offline; cấu hình mới chỉ thay thông tin Wi-Fi/API khi bạn nhấn **Lưu và
kết nối**. Nếu đang ở portal và muốn quay lại Wi-Fi đã lưu, giữ BOOT khoảng 5
giây rồi thả ra lần nữa.

Nếu có máy tính nối cổng CH343P, vẫn có thể mở monitor:

```bash
idf.py -p COM_PORT monitor
```

Gõ `wifi-setup` rồi nhấn Enter để mở portal; `wifi-cancel` để quay lại Wi-Fi đã
lưu mà không lưu cấu hình mới. Giữ **BOOT** khi nhả **RST** sẽ vào ROM download
mode, không phải portal cấu hình.

## 3. Build và nạp

Mở terminal ESP-IDF tại thư mục firmware:

```bash
rm -f sdkconfig
rm -rf build
idf.py set-target esp32s3
idf.py build
idf.py -p COM_PORT flash monitor
```

Trên PowerShell của Windows, nếu thư mục firmware đã từng được build, hãy đóng
monitor rồi xóa cấu hình build cũ trước:

```powershell
Remove-Item sdkconfig -ErrorAction SilentlyContinue
Remove-Item build -Recurse -Force -ErrorAction SilentlyContinue
idf.py set-target esp32s3
idf.py build
idf.py -p COM7 flash monitor
```

Việc xóa `sdkconfig` và `build` chỉ tạo lại cấu hình/build trên máy tính; không
xóa Wi-Fi/API key đã lưu trong NVS của ESP32. Khi khởi động, log phải ghi
`Cau hinh build: USB hub ngoai 1 tang ENABLED`. Nếu ghi `DISABLED`, chưa nên
kiểm tra hub cho tới khi build lại đúng cấu hình.

Ví dụ Windows:

```bash
idf.py -p COM7 flash monitor
```

Ví dụ macOS:

```bash
idf.py -p /dev/cu.wchusbserialXXXX flash monitor
```

Nếu không vào chế độ nạp:

1. Giữ nút **BOOT**.
2. Nhấn rồi thả **RST**.
3. Thả **BOOT**.
4. Chạy lại lệnh `flash`.

## 4. Thứ tự cắm dây

1. Chưa cắm cảm biến.
2. Cắm máy tính vào cổng **CH343P**.
3. Nạp firmware và mở monitor.
4. Cấp nguồn 5V ổn định cho board.
5. Nếu nối trực tiếp, cắm cảm biến qua cáp OTG vào cổng **USB&OTG**.
6. Nếu dùng hub có nguồn:
   - cấp 5V cho đúng cổng **Power/PD input** của hub;
   - cắm cảm biến vào USB-A downstream của hub;
   - cắm dây upstream liền của hub vào cổng **USB&OTG** của ESP32-S3.
   Máy tính chỉ cấp điện vào cổng Power/PD của hub, không được trở thành host
   dữ liệu đồng thời với ESP32-S3.

Log đúng:

```text
Da nhan USB hub: VID=0x.... PID=0x....; cho cam bien o cong downstream
Thiet bi USB: VID=0x1A86 PID=0x7523 class=0xFF
Da mo cam bien USB o 9600 baud, 8N1
Reading #1: {"temperature":28.6,...}
BLE san sang: DURIAN-SENSOR-AB12
Wi-Fi da ket noi
Da gui du lieu len Durian Smart Farm (HTTP 200)
```

## 5. Kết nối Sensor App

1. Bật Bluetooth và quyền thiết bị ở gần trên điện thoại.
2. Mở Sensor App.
3. Chọn kết nối BLE.
4. Chọn thiết bị tên `DURIAN-SENSOR-xxxx`.

Gateway tự phát JSON sau mỗi khung Modbus hợp lệ, nên Sensor App không cần cắm
cáp vào cảm biến.

Nếu dùng đầu dò SHT40, nối đỏ vào 3.3 V, đen vào GND, xanh SDA vào GPIO4 và
vàng SCL vào GPIO5; không cấp 5 V cho SHT40. Log `SHT40 #...` xác nhận đã có
số đo không khí tán cây; trong JSON `Reading #...`, `airTemperature` và
`airHumidity` sẽ là `null` nếu chưa có số đo mới.

Đây là **BLE Nordic UART**, không phải Bluetooth Classic. Vì vậy thiết bị có thể
không xuất hiện trong danh sách ghép đôi Bluetooth thông thường của Android/iOS.
Hãy tìm thiết bị trong Sensor App hoặc một ứng dụng BLE scanner như nRF Connect.
Gateway cũng phát BLE ngay khi mới nạp firmware, trước cả bước cấu hình Wi-Fi;
trong giai đoạn đó thiết bị vẫn chưa có dữ liệu cảm biến để gửi.

Firmware dùng bảng phân vùng `partitions.csv` với vùng ứng dụng 4 MB và cấu hình
flash 16 MB dành cho module ESP32-S3-WROOM-1-N16R8. Sau khi thay đổi
`sdkconfig.defaults` hoặc bảng phân vùng, phải xóa `sdkconfig` và thư mục `build`
trước khi build lại; `idf.py fullclean` một mình không đặt lại các giá trị đã
lưu trong `sdkconfig`.

## 6. Nguồn ngoài vườn

Cảm biến USB lấy 5V từ cổng OTG khi nối trực tiếp. Nhiều board không cấp đủ
dòng từ cổng OTG khi chỉ chạy pin. Khi thử nghiệm nên dùng nguồn **5V tối thiểu
2A** hoặc USB hub OTG có cấp nguồn. Firmware bật hỗ trợ **một tầng hub ngoài**;
không xâu chuỗi nhiều hub.

Không nối hai nguồn 5V đối đầu nhau và không đặt board trần ngoài trời. Dùng hộp
IP65, đầu cáp chống nước, cầu chì nhỏ ở nguồn vào và bộ hạ áp ổn định.

## 7. Cảm biến nhiệt độ và độ ẩm tán cây SHT40

Với đầu dò có màu dây như ảnh sản phẩm:

| Dây SHT40 | Kết nối ESP32-S3 |
| --- | --- |
| Đỏ (VCC) | 3V3 |
| Đen (GND) | GND |
| Xanh lá (SDA) | GPIO4 |
| Vàng (SCL) | GPIO5 |

SHT40 chỉ nhận nguồn **1,08–3,6 V**: cấp từ **3V3**, tuyệt đối không nối dây đỏ
vào 5V. Màu dây có thể khác giữa nhà bán; đối chiếu nhãn SDA/SCL/VCC/GND của
đúng đầu dò, không chỉ dựa vào màu. Firmware dùng I²C 100 kHz, thử địa chỉ
0x44, 0x45 và 0x46, đọc mỗi 10 giây và kiểm tra CRC trước khi nhận mẫu. Nếu đầu dò
không phản hồi, log sẽ báo tìm SHT40 không thành công và phần đo đất vẫn hoạt
động bình thường. Internal pull-up của ESP32 được bật; dây dài hoặc đầu dò không
có điện trở kéo lên có thể cần điện trở ngoài khoảng 4,7 kΩ từ SDA/SCL lên 3V3.

Log bình thường:

```text
I2C SHT40 san sang: SDA GPIO4, SCL GPIO5, 100 kHz
Da tim thay SHT40 tai dia chi I2C 0x44
SHT40 #12: nhiet do khong khi tan cay 27.4 C, do am 81.2 %
```

## 8. Cảm biến nhiệt độ bề mặt cành DS18B20

Đầu dò DS18B20 dùng giao tiếp 1-Wire, độc lập với SHT40 và cảm biến đất:

| Chân DS18B20 | Kết nối ESP32-S3 |
| --- | --- |
| VDD | 3V3 |
| GND | GND |
| DQ / DATA | GPIO18 |

Gắn điện trở kéo lên **4,7 kΩ giữa DQ và 3V3**. Không nối DQ vào 5V. Màu dây
có thể khác theo nhà bán; hãy đối chiếu nhãn chân trên đúng đầu dò. Firmware
đọc DS18B20 mỗi 10 giây, kiểm tra CRC và loại số đo cũ sau 30 giây. Log
`DS18B20 #...: nhiet do be mat canh ...` xác nhận cảm biến đã đọc được; trong
JSON, trường riêng là `branchTemperature`. `temperature` vẫn là nhiệt độ đất,
còn `airTemperature` là nhiệt độ không khí từ SHT40.

## 9. Nếu không có dữ liệu

Gửi lại toàn bộ ba dòng đầu xuất hiện sau khi cắm cảm biến:

```text
Da nhan USB hub: VID=... (nếu dùng hub)
Thiet bi USB: VID=...
Da mo ... / Khong mo ...
Khung Modbus ... / Reading ...
```

Nếu USB mở được nhưng không có `Reading`, có thể cảm biến dùng địa chỉ Modbus
khác `0x01`, sai baudrate/nguồn, hoặc cáp OTG không phải cáp dữ liệu. Firmware
mới cũng ghi rõ từng trường hợp:

```text
Gui poll: reg=0x0000 count=4 (block am/nhiet/EC/pH)
Nhan block 0x0000: am=72.0 nhiet=30.6 EC=1320 pH=6.9
Gui poll: reg=0x001E count=3 (block N/P/K)
Nhan block 0x001E: N=102 P=34 K=310
Reading #1: ...
```

Nếu thấy `Cam bien tu choi Modbus: ma loi ...` thì gateway đã nhận được phản
hồi, nhưng địa chỉ/bản đồ thanh ghi chưa đúng. Nếu chỉ thấy `Gui poll` mà
không thấy `Nhan block`, `Reading` hoặc lỗi Modbus, cần kiểm tra nguồn 5V
OTG, cáp USB-C có truyền dữ liệu và đúng cổng `USB&OTG`. Với cảm biến là
RS485 trần, không thể cắm trực tiếp bằng cáp USB-C: phải có bộ chuyển
USB-RS485 tương thích CH34x/CP210x/FTDI.

Nếu chỉ thấy dòng `Da nhan USB hub` nhưng không thấy `Thiet bi USB:
VID=0x1A86 PID=0x7523`, kiểm tra lại cổng cấp nguồn riêng của hub, dây upstream
và thử đổi cổng USB-A trên hub. Hub phải hoạt động như USB hub dữ liệu, không
chỉ là bộ chia nguồn.

Các giá trị địa chỉ và bản đồ mặc định nằm trong `main/gateway_config.h`;
địa chỉ cảm biến mặc định là `0x01`, baudrate là `9600 8N1`.

## 10. Lưu theo biến động và khi mất mạng

- Gateway so sánh các lần đọc cảm biến đất, SHT40 và DS18B20, lưu khi thay đổi vượt ngưỡng qua
  3 lần đọc hợp lệ liên tiếp. Ngưỡng mặc định: độ ẩm đất 2 điểm %, nhiệt độ đất
  0,5 °C, pH 0,2, EC 50 µS/cm; nhiệt độ không khí và nhiệt độ bề mặt cành
  0,5 °C, độ ẩm không khí 3 điểm %; N/P/K cần đổi ít nhất 20 mg/kg và khoảng 10%.
- SHT40 được đọc 10 giây/lần; dữ liệu không còn mới sau 30 giây sẽ bị loại khỏi
  mẫu tiếp theo, không dùng lại số đo không còn cập nhật.
- DS18B20 được đọc 10 giây/lần; nhiệt độ cành không được thay thế bằng số đo SHT40.
- Khi gateway có Wi-Fi và có số đo đất mới, gateway gửi một mẫu live lên
  dashboard mỗi 10 giây. Mẫu này dùng endpoint tạm thời, chỉ phát SSE khi có
  người đang mở dashboard của vườn và không tạo bản ghi lịch sử trên máy chủ.
- Lần đọc 10 giây dùng để phát hiện biến động; lịch sử máy chủ chỉ ghi mẫu khi
  biến động vượt ngưỡng ổn định, tối thiểu cách nhau 2 phút, hoặc khi đến nhịp
  dự phòng 30 phút. Vì vậy không tạo một bản ghi lịch sử cho mỗi lần đọc.
- Không lưu từng lần đọc Modbus 2 giây, không dùng chỉ số độ phì tham khảo làm
  điều kiện kích hoạt và không lưu dữ liệu demo BLE.
- Mẫu được ghi vào phân vùng flash riêng 1 MiB; cấu hình Wi-Fi/API key trong
  NVS vẫn nằm ở phân vùng cũ.
- Hàng đợi giữ tối đa 16.256 mẫu; thời gian lưu phụ thuộc tần suất biến động.
  Nếu liên tục có một mẫu mới mỗi 2 phút, dung lượng tương đương khoảng 22 ngày.
  Khi hàng đợi đầy, mẫu cũ nhất bị loại để chừa chỗ cho mẫu mới.
- Khi có Internet, gateway gửi mẫu cũ trước; chỉ đánh dấu đã gửi sau khi API
  xác nhận. Mỗi mẫu có ID ổn định để lần gửi lại không tạo bản ghi trùng.
- Thời điểm đo gốc được đồng bộ qua NTP và giữ trong hàng đợi. Nếu gateway chưa
  đồng bộ được giờ trước khi bị mất mạng, máy chủ sẽ dùng thời điểm nhận mẫu
  thay cho thời điểm đo chưa xác định.
- Bộ nhớ flash giữ hàng đợi qua lần khởi động lại. Mất điện thì cảm biến không
  thể tạo mẫu mới trong lúc tắt nguồn; các mẫu đã lưu vẫn còn.

Sau khi cập nhật bảng phân vùng, hãy xóa cấu hình build cũ trên máy tính rồi
build và nạp lại như mục 3. Không dùng `idf.py erase-flash` nếu muốn giữ Wi-Fi,
API key và các mẫu đang chờ gửi; lệnh đó xóa toàn bộ flash.

Kiểm thử định dạng bản ghi queue trên máy tính có `g++`:

```bash
g++ -std=c++17 tests/gateway_live_sample_test.cpp \
  -o /tmp/gateway-live-sample-test
/tmp/gateway-live-sample-test
g++ -std=c++17 tests/gateway_ble_sample_test.cpp \
  -o /tmp/gateway-ble-sample-test
/tmp/gateway-ble-sample-test
g++ -std=c++17 tests/ds18b20_codec_test.cpp -o /tmp/ds18b20-codec-test
/tmp/ds18b20-codec-test
g++ -std=c++17 tests/sample_spool_record_test.cpp -o /tmp/sample-spool-test
/tmp/sample-spool-test
g++ -std=c++17 tests/sample_change_policy_test.cpp \
  -o /tmp/sample-change-policy-test
/tmp/sample-change-policy-test
g++ -std=c++17 -I main tests/soil_modbus_registers_test.cpp \
  -o /tmp/soil-modbus-registers-test
/tmp/soil-modbus-registers-test
g++ -std=c++17 tests/sht40_protocol_test.cpp -o /tmp/sht40-protocol-test
/tmp/sht40-protocol-test
g++ -std=c++17 -I tests/stubs -I main main/sample_spool.cpp \
  tests/sample_spool_host_stubs.cpp tests/sample_spool_test.cpp \
  -o /tmp/sample-spool-queue-test
/tmp/sample-spool-queue-test
```
