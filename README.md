# Heart Alert System

Alat pemantau detak jantung (BPM) dan kadar oksigen (SpO2) berbasis **ESP32 + MAX30102**.
Hasil tampil di OLED, dipantau lewat **Blynk**, notifikasi abnormal dikirim via **WhatsApp (Fonnte)**, dan data dicatat ke **Google Sheets**.

![Rangkaian](docs/rangkaian.png)

Simulasi rangkaian: https://mokxi.com/p/E7TA0WHDHHmgecjg (file diagram: `diagram/heart-alert-system.json`)

## Fitur
- **Mode Auto**: sensor membaca jari -> hitung BPM (filter + autocorrelation, median 3 data) dan SpO2 (rasio AC/DC merah/IR).
- **Mode Manual (demo)**: BPM dan SpO2 diatur lewat slider Blynk.
- Klasifikasi: **Normal** (LED hijau), **Lambat** < 60 BPM (LED kuning + WA), **Cepat** > 120 BPM (LED merah + WA).
- WA anti-spam: minimal 1 menit antar pesan. Data ke Google Sheets tiap 10 detik.
- WiFi lewat WiFiManager (AP `Fonnte-ESP32`), tanpa hardcode SSID.

## Perangkat
| Komponen | Pin ESP32 |
|---|---|
| MAX30102 + OLED SH1106 (I2C) | SDA 21, SCL 22 |
| LED merah | 18 |
| LED hijau | 19 |
| LED kuning | 23 |
| LED biru (sistem menyala) | 27 |

Daya: baterai AA x4 -> slide switch -> LM2596 (5 V) -> VIN ESP32.

## Library (Arduino IDE)
- Blynk
- WiFiManager (tzapu)
- Adafruit GFX Library
- Adafruit SH110X
- SparkFun MAX3010x Sensor Library (`MAX30105.h`)

## Datastream Blynk
| Pin | Fungsi |
|---|---|
| V0 | Judul (teks) |
| V2 | BPM |
| V4 | SpO2 |
| V5 / V6 / V7 | LED virtual hijau / merah / kuning |
| V8 | Switch mode (0 auto, 1 manual) |
| V9 | Slider BPM simulasi (0-250) |
| V10 | Slider SpO2 simulasi (0-100) |

## Cara pakai
1. Salin `secrets.example.h` menjadi `secrets.h`, isi token Blynk, token Fonnte, nomor WA, dan URL Google Apps Script.
2. Buka `heart-alert-system.ino` di Arduino IDE, pilih board ESP32, lalu upload.
3. Sambungkan HP ke WiFi `Fonnte-ESP32` (password `fonnte123`) untuk mengatur WiFi.
4. Tempelkan jari ke sensor saat layar meminta.

> `secrets.h` sudah masuk `.gitignore`. Jangan pernah di-commit.
