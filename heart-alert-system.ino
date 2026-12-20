// ============================================================================
//  HEART ALERT SYSTEM
//  ESP32 + MAX30102 (BPM & SpO2) + OLED SH1106 + Blynk + WhatsApp (Fonnte)
//  + Google Sheets
//
//  Alur program :
//  1. Inisialisasi -> LED biru menyala -> jalankan Blynk.
//  2. MODE AUTO   : OLED "Tempelkan jari anda" -> sensor menunggu jari
//                   (maksimal 10 detik). Kalau tidak ada jari -> OLED
//                   "Tidak ada sentuhan" -> ulangi.
//                   Kalau jari terdeteksi -> hitung BPM & SpO2.
//     MODE MANUAL : nilai BPM (V9) dan SpO2 (V10) dimasukkan lewat Blynk.
//  3. Klasifikasi: NORMAL (LED hijau) / LAMBAT (LED kuning + WA) /
//                  CEPAT (LED merah + WA).
//  4. OLED menampilkan BPM & SpO2, data dikirim ke Google Sheets tiap 10 detik.
//  5. "Tombol ON?" = slide switch daya. Kalau dimatikan, alat berhenti total.
//
//  Datastream Blynk:
//    V0 = judul (teks)      V2 = BPM        V4 = SpO2
//    V5 = LED virtual hijau V6 = LED merah  V7 = LED kuning
//    V8 = switch mode (0 auto, 1 manual)
//    V9 = slider BPM simulasi (0 - 250)
//    V10 = slider SpO2 simulasi (0 - 100)   <-- BARU, buat di Blynk Cloud
// ============================================================================


// ======================= KONFIGURASI BLYNK & RAHASIA =======================
// Token/nomor/URL disimpan di secrets.h (tidak ikut git). Template: secrets.example.h
#include "secrets.h"                       // BLYNK_TEMPLATE_ID, BLYNK_TEMPLATE_NAME, BLYNK_AUTH_TOKEN, FONNTE_TOKEN, TARGET_NUMBER, SCRIPT_URL
#define BLYNK_PRINT Serial                         // Log debug Blynk dicetak ke Serial Monitor


// ======================= LIBRARY =======================
#include <Wire.h>                 // Komunikasi I2C
#include <WiFi.h>                 // Koneksi WiFi ESP32
#include <WiFiClientSecure.h>     // Koneksi HTTPS (SSL)
#include <HTTPClient.h>           // Mengirim request HTTP (GET/POST)
#include <WiFiManager.h>          // Portal konfigurasi WiFi otomatis (tanpa hardcode SSID)
#include <Adafruit_GFX.h>         // Library grafis dasar (teks, bentuk)
#include <Adafruit_SH110X.h>      // Driver OLED SH1106
#include "MAX30105.h"             // Driver sensor MAX30102/MAX30105
#include <BlynkSimpleEsp32.h>     // Library Blynk untuk ESP32


// ======================= KONFIGURASI WHATSAPP (FONNTE) =======================
// FONNTE_TOKEN dan TARGET_NUMBER ada di secrets.h


// ======================= KONFIGURASI OLED =======================
#define i2c_Address 0x3c      // Alamat I2C layar OLED
#define SCREEN_WIDTH 128      // Lebar layar (piksel)
#define SCREEN_HEIGHT 64      // Tinggi layar (piksel)
#define OLED_RESET -1         // -1 = OLED tidak punya pin reset


// ======================= PIN LED =======================
#define LED_RED 18            // LED merah    = detak terlalu cepat
#define LED_GREEN 19          // LED hijau    = detak normal
#define LED_YELLOW 23         // LED kuning   = detak terlalu lambat
#define LED_BLUE 27           // LED biru     = sistem sudah menyala (setelah inisialisasi)


// ======================= BUFFER DATA SENSOR =======================
#define BUFFER_SIZE 50        // 2 detik data (50 sampel pada 25 Hz)
uint32_t irBuffer[BUFFER_SIZE];    // Menyimpan pembacaan cahaya inframerah (IR)
uint32_t redBuffer[BUFFER_SIZE];   // Menyimpan pembacaan cahaya merah


// ======================= KONFIGURASI GOOGLE SHEETS =======================
// URL Web App Google Apps Script yang menerima data
const String scriptURL = SCRIPT_URL;
const String sheetKey = "";                  // isi kalau Apps Script memakai kunci, kosongkan kalau tidak
const unsigned long jedaSheet = 10000;       // kirim ke Google Sheets tiap 10 detik
unsigned long timerSheet = 0;                // Waktu terakhir data dikirim ke Sheets


// ======================= OBJEK PERANGKAT =======================
// Sensor (alamat 0x57) dan OLED (alamat 0x3C) berbagi satu jalur I2C: Wire (SDA=21, SCL=22).
// Alamatnya berbeda, jadi keduanya bisa dipasang paralel di dua pin yang sama.
// Clock dipatok 400 kHz sebelum dan sesudah kirim ke OLED, supaya kecepatan bus
// sensor tidak turun ke 100 kHz setelah layar diperbarui.
Adafruit_SH1106G display = Adafruit_SH1106G(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET, 400000UL, 400000UL);
WiFiManager wifiManager;      // Pengelola koneksi WiFi
MAX30105 sensor;              // Objek sensor detak jantung & oksigen


// ======================= STATE MACHINE (ALUR LAYAR) =======================
// WELCOME     = menampilkan sapaan awal
// WAIT_FINGER = menunggu jari ditempelkan (maksimal 10 detik, lalu "Tidak ada sentuhan")
// MEASURING   = jari terdeteksi, sedang mengukur
enum State { WELCOME, WAIT_FINGER, MEASURING };
State state = WELCOME;        // Status awal saat alat menyala


// ======================= TIMER & DELAY =======================
unsigned long timerWelcome = 0;   // Waktu mulai layar sapaan
unsigned long timerFinger = 0;    // Waktu jari mulai tidak terdeteksi
unsigned long timerKirim = 0;     // Waktu terakhir WhatsApp dikirim

const unsigned long welcomeDelay = 2000;   // Lama layar sapaan (2 detik)
const unsigned long fingerDelay = 5000;    // Jari lepas 5 detik -> kembali ke layar "tempelkan jari"
const unsigned long jedaKirim = 60000;     // minimal 1 menit antar pesan WA (anti-spam)

const uint32_t batasIR = 50000;   // Nilai IR minimum yang dianggap "ada jari"

// Batas klasifikasi detak jantung
const int BATAS_LAMBAT = 60;      // di bawah ini = lambat
const int BATAS_CEPAT = 120;      // di atas ini = cepat


// ======================= MENUNGGU JARI (10 DETIK) =======================
unsigned long timerTunggu = 0;            // kapan mulai menunggu jari
unsigned long timerTanpaSentuhan = 0;     // kapan layar "Tidak ada sentuhan" mulai tampil
bool layarTanpaSentuhan = false;          // true saat layar "Tidak ada sentuhan" tampil
const unsigned long tungguDeteksi = 10000;     // batas waktu menunggu jari (10 detik)
const unsigned long lamaTanpaSentuhan = 2000;  // lama layar "Tidak ada sentuhan" (2 detik)


// ======================= HASIL PENGUKURAN =======================
int32_t spo2;             // Kadar oksigen darah (%)
int32_t heartRate;        // Detak jantung (BPM)
int8_t validSpO2;         // 1 jika SpO2 valid, 0 jika tidak
int8_t validHeartRate;    // 1 jika BPM valid, 0 jika tidak

int hitungAbnormal = 0;   // Penghitung pembacaan abnormal (di-reset saat jari lepas)
bool pernahKirim = false; // Sudah pernah mengirim WA atau belum (untuk logika jeda)


// ======================= VARIABEL ANIMASI =======================
unsigned long timerTitik = 0;    // Timer animasi titik loading
unsigned long timerKedip = 0;    // Timer teks berkedip
int jumlahTitik = 0;             // Jumlah titik loading saat ini (0-3)
bool teksNyala = true;           // Status teks kedip: tampil / hilang
unsigned long timerUkur = 0;     // kapan jari mulai terdeteksi
bool hatiBesar = false;          // Ikon hati sedang besar atau kecil (efek berdetak)
bool layarHasil = false;         // true kalau layar hasil sudah tampil

// Nilai terakhir yang valid, ini yang ditampilkan di layar
int32_t tampilBPM = 0;
int32_t tampilSpO2 = 0;

const unsigned long lamaMuncul = 1000;   // teks tampil (ms)
const unsigned long lamaHilang = 300;    // teks hilang (ms)


// ======================= MODE MANUAL (UNTUK DEMO) =======================
// V8  = switch mode (0 = auto, 1 = manual)
// V9  = slider BPM simulasi (0 - 250)
// V10 = slider SpO2 simulasi (0 - 100)
bool modeManual = false;      // dari Blynk (permintaan mode)
bool sedangManual = false;    // mode yang sedang benar-benar dijalankan

int bpmManual = 75;               // Nilai BPM simulasi dari slider V9
int spo2Manual = 98;              // Nilai SpO2 simulasi dari slider V10
bool manualBerubah = false;       // Penanda ada perubahan dari Blynk yang belum diproses
unsigned long timerManual = 0;    // Timer pengiriman data manual ke Blynk
unsigned long timerUbah = 0;      // kapan slider terakhir digeser
const unsigned long tungguSlider = 800;   // tunggu slider berhenti (ms)
int jenisTerakhirWA = 0;          // jenis yang terakhir dikirim lewat WA

const char *namaSimulasi[3] = { "NORMAL", "LAMBAT", "CEPAT" };   // Label status simulasi

// Menentukan jenis detak dari BPM simulasi
// 0 = normal, 1 = lambat, 2 = cepat (batas sama dengan mode auto)
int jenisManual() {
  if (bpmManual > BATAS_CEPAT) return 2;    // Di atas batas = cepat
  if (bpmManual < BATAS_LAMBAT) return 1;   // Di bawah batas = lambat
  return 0;                                 // Selain itu normal
}


// ======================= CALLBACK BLYNK =======================

// Dipanggil otomatis saat switch mode (V8) di aplikasi Blynk diubah
BLYNK_WRITE(V8) {
  modeManual = param.asInt() == 1;   // 1 = manual, 0 = auto
  manualBerubah = true;              // Tandai agar diproses di loop
}

// Dipanggil otomatis saat slider BPM (V9) digeser
BLYNK_WRITE(V9) {
  bpmManual = constrain(param.asInt(), 0, 250);   // Batasi nilai 0-250
  manualBerubah = true;
  timerUbah = millis();                           // Catat waktu geser terakhir
}

// Dipanggil otomatis saat slider SpO2 (V10) digeser
BLYNK_WRITE(V10) {
  spo2Manual = constrain(param.asInt(), 0, 100);  // Batasi nilai 0-100
  manualBerubah = true;
  timerUbah = millis();
}

// Setiap tersambung, widget di aplikasi disamakan dengan alat
BLYNK_CONNECTED() {
  Blynk.virtualWrite(V0, "HEART ALERT SYSTEM");   // judul cukup dikirim sekali saat tersambung
  Blynk.virtualWrite(V8, modeManual ? 1 : 0);
  Blynk.virtualWrite(V9, bpmManual);
  Blynk.virtualWrite(V10, spo2Manual);
}


// ======================= FUNGSI BANTU: URL ENCODE =======================
// Mengubah teks agar aman dikirim lewat URL / form
// (spasi, baris baru, dan simbol diubah menjadi format %XX)
String urlEncode(String text) {
  String encoded = "";
  for (unsigned int i = 0; i < text.length(); i++) {
    uint8_t c = text[i];
    // Karakter aman dibiarkan apa adanya
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      encoded += char(c);
    } else {
      // Karakter lain diubah jadi %HEX
      char hex[4];
      sprintf(hex, "%%%02X", c);
      encoded += hex;
    }
  }
  return encoded;
}


// ======================= KIRIM WHATSAPP (FONNTE) =======================
void kirimWhatsApp(String pesan) {
  // Batalkan kalau WiFi tidak tersambung
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi putus, pesan tidak dikirim");
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();   // Lewati verifikasi sertifikat SSL (praktis, tapi kurang aman)
  HTTPClient http;

  // Siapkan request POST ke API Fonnte
  http.begin(client, "https://api.fonnte.com/send");
  http.addHeader("Authorization", FONNTE_TOKEN);
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");

  // Susun isi form: nomor tujuan, pesan, dan jeda antar nomor (2 detik)
  String body = "target=" + urlEncode(TARGET_NUMBER);
  body += "&message=" + urlEncode(pesan);
  body += "&delay=2";

  // Kirim dan tampilkan respon di Serial Monitor
  int httpCode = http.POST(body);
  Serial.println("HTTP Code: " + String(httpCode));
  Serial.println(http.getString());
  http.end();
}


// ======================= KIRIM DATA KE GOOGLE SHEETS =======================
// Kirim BPM, SpO2, dan status ke Google Sheets (Apps Script)
void kirimKeSheet(int32_t bpm, int32_t kadarO2, bool manual) {
  // Batalkan kalau WiFi tidak tersambung
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi putus, data sheet tidak dikirim");
    return;
  }

  // Tentukan status teks berdasarkan BPM
  String status = "Normal";
  if (bpm < BATAS_LAMBAT) status = "Lambat";
  else if (bpm > BATAS_CEPAT) status = "Cepat";

  WiFiClientSecure client;
  client.setInsecure();   // Lewati verifikasi sertifikat SSL
  HTTPClient http;

  // Susun URL berisi parameter data (metode GET)
  String url = scriptURL + "?bpm=" + String(bpm) + "&spO2=" + String(kadarO2);
  url += "&status=" + status;
  url += String("&mode=") + (manual ? "manual" : "auto");   // Catat sumber data: manual / auto
  if (sheetKey.length() > 0) url += "&key=" + urlEncode(sheetKey);   // Tambah kunci jika dipakai

  http.begin(client, url);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);   // Apps Script selalu redirect
  http.setTimeout(5000);                                    // Batas tunggu 5 detik

  int httpCode = http.GET();
  Serial.println("Sheet HTTP Code: " + String(httpCode) + " | Status: " + status);
  http.end();
}


// ======================= FUNGSI TAMPILAN OLED =======================

// Menampilkan dua baris teks sederhana di tengah layar
void tampilDua(const char *baris1, const char *baris2) {
  display.clearDisplay();                 // Hapus layar
  display.setTextColor(SH110X_WHITE);
  display.setTextSize(1);
  display.setCursor(5, 20);               // Baris pertama
  display.println(baris1);
  display.setCursor(5, 35);               // Baris kedua
  display.println(baris2);
  display.display();                      // Kirim buffer ke layar
}

// Layar sapaan awal: "Hai pengguna!" dengan huruf besar
void displayWelcome() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);
  display.setTextSize(2);
  display.setCursor(15, 15);
  display.println("Hai");
  display.setCursor(15, 38);
  display.println("pengguna!");
  display.display();
}

// Layar "tempelkan jari" dengan teks berkedip
void displayTap() {
  if (teksNyala) {
    tampilDua("Silahkan Tempelkan", "Jari Anda");
  } else {
    display.clearDisplay();   // Fase "hilang": layar dikosongkan
    display.display();
  }
}

// Mulai (atau mulai ulang) fase menunggu jari: layar "Tempelkan jari" + hitung mundur 10 detik
void mulaiTungguJari() {
  state = WAIT_FINGER;
  teksNyala = true;
  layarTanpaSentuhan = false;
  timerKedip = millis();
  timerTunggu = millis();
  displayTap();
}

// Titik loading: "", ".", "..", "..."
String titik() {
  return String("...").substring(0, jumlahTitik);
}

// Layar "Mengukur" dengan animasi titik loading
void displayMengukur() {
  String baris2 = "Jangan bergerak" + titik();
  tampilDua("Mengukur", baris2.c_str());
}

// Menggambar ikon hati (2 lingkaran + 1 segitiga)
// x, y = titik tengah atas hati, r = ukuran
void gambarHati(int x, int y, int r) {
  display.fillCircle(x - r, y, r, SH110X_WHITE);    // Lengkung kiri
  display.fillCircle(x + r, y, r, SH110X_WHITE);    // Lengkung kanan
  display.fillTriangle(x - 2 * r, y + r / 3,        // Ujung bawah hati
                       x + 2 * r, y + r / 3,
                       x, y + 2 * r + r / 2, SH110X_WHITE);
}

// Layar hasil: BPM, SpO2, status, dan ikon hati berdetak
void displayResult() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);
  display.setTextSize(1);

  // Baris judul: beda antara mode simulasi dan mode biasa
  display.setCursor(0, 0);
  if (sedangManual) {
    display.print("SIMULASI: ");
    display.println(bpmManual > 0 ? namaSimulasi[jenisManual()] : "-");
  } else {
    display.println("Hasil Pengukuran");
  }

  // Baris BPM (titik loading kalau belum ada nilai)
  display.setCursor(0, 20);
  display.print("BPM  : ");
  if (tampilBPM > 0) display.println(tampilBPM);
  else display.println(titik());

  // Baris SpO2 (titik loading kalau belum ada nilai)
  display.setCursor(0, 35);
  display.print("SpO2 : ");
  if (tampilSpO2 > 0) {
    display.print(tampilSpO2);
    display.println("%");
  } else {
    display.println(titik());
  }

  // Baris status: Lambat / Cepat / Normal
  display.setCursor(0, 50);
  display.print("Status: ");
  if (tampilBPM <= 0) display.println(titik());
  else if (tampilBPM < BATAS_LAMBAT) display.println("Lambat");
  else if (tampilBPM > BATAS_CEPAT) display.println("Cepat");
  else display.println("Normal");

  // Ikon hati di kanan; ukurannya berganti untuk efek berdetak
  gambarHati(104, 27, hatiBesar ? 8 : 6);

  display.display();
  layarHasil = true;   // Tandai bahwa layar hasil sudah tampil
}


// ======================= UPDATE ANIMASI =======================
// Dipanggil terus selama ambil sampel, jadi animasi tetap jalan
void updateAnimasi(bool adaJari) {
  if (modeManual) return;   // layar dipegang mode manual

  unsigned long sekarang = millis();

  // Animasi titik loading: berganti tiap 250 ms
  bool titikGanti = false;
  if (sekarang - timerTitik >= 250) {
    timerTitik = sekarang;
    jumlahTitik = (jumlahTitik + 1) % 4;
    titikGanti = true;
  }

  if (state == WAIT_FINGER) {
    // Jari terdeteksi: langsung pindah, tidak menunggu loop()
    if (adaJari) {
      state = MEASURING;
      timerUkur = sekarang;
      timerFinger = 0;
      layarHasil = false;
      layarTanpaSentuhan = false;
      displayMengukur();
      return;
    }

    // Layar "Tidak ada sentuhan" sedang tampil: tahan 2 detik, lalu ulangi dari awal
    if (layarTanpaSentuhan) {
      if (sekarang - timerTanpaSentuhan >= lamaTanpaSentuhan) {
        mulaiTungguJari();
      }
      return;
    }

    // Sudah 10 detik menunggu tanpa jari -> tampilkan "Tidak ada sentuhan"
    if (sekarang - timerTunggu >= tungguDeteksi) {
      layarTanpaSentuhan = true;
      timerTanpaSentuhan = sekarang;
      tampilDua("Tidak ada", "sentuhan");
      return;
    }

    // Belum ada jari: teks "Tempelkan jari" berkedip
    // (muncul 1 detik, hilang 0,3 detik)
    if (sekarang - timerKedip >= (teksNyala ? lamaMuncul : lamaHilang)) {
      timerKedip = sekarang;
      teksNyala = !teksNyala;
      displayTap();
    }
  } else if (state == MEASURING && adaJari) {
    // Selama layar hasil belum muncul, tampilkan animasi "Mengukur"
    if (!layarHasil) {
      if (titikGanti) displayMengukur();
      return;
    }

    // Kecepatan deg-degan mengikuti BPM
    // periode = durasi satu detakan (ms); hati membesar selama 180 ms
    unsigned long periode = tampilBPM > 0 ? 60000UL / tampilBPM : 1000;
    bool besar = (sekarang % periode) < 180;
    bool masihLoading = tampilBPM == 0 || tampilSpO2 == 0;

    // Gambar ulang layar hanya jika ukuran hati berubah atau titik loading perlu diganti
    if (besar != hatiBesar || (titikGanti && masihLoading)) {
      hatiBesar = besar;
      displayResult();
    }
  }
}


// ======================= AMBIL SAMPEL SENSOR =======================
// Mengisi buffer mulai dari indeks "mulai" sampai penuh
void ambilSampel(int mulai) {
  for (int i = mulai; i < BUFFER_SIZE; i++) {
    unsigned long mulaiTunggu = millis();

    // Tunggu sampai sensor punya data baru
    while (!sensor.available()) {
      sensor.check();   // Baca FIFO sensor
      delay(1);

      // 1 detik tanpa data = sensor macet, nyalakan ulang
      if (millis() - mulaiTunggu > 1000) {
        Serial.println("Sensor macet, reset...");
        if (sensor.begin(Wire, I2C_SPEED_FAST)) {
          sensor.setup(60, 4, 2, 100, 411, 4096);
        }
        mulaiTunggu = millis();
      }
    }

    // Simpan data cahaya merah & IR, lalu maju ke sampel berikutnya
    redBuffer[i] = sensor.getRed();
    irBuffer[i] = sensor.getIR();
    sensor.nextSample();

    updateAnimasi(irBuffer[i] >= batasIR);     // Jaga animasi layar tetap berjalan
    if (Blynk.connected()) Blynk.run();        // Jaga koneksi Blynk tetap hidup
  }
}


// ======================= FILTER MEDIAN BPM =======================
// Filter median: ambil nilai tengah dari 3 pembacaan BPM terakhir
int32_t riwayat[3];    // Menyimpan 3 pembacaan terakhir
int jumlahData = 0;    // Berapa data yang sudah terkumpul
int posisi = 0;        // Posisi tulis berikutnya (buffer melingkar)

void saringBPM() {
  // Buang pembacaan tidak valid atau di luar rentang wajar (30-220 BPM)
  if (!validHeartRate || heartRate < 30 || heartRate > 220) {
    validHeartRate = 0;
    return;
  }

  // Simpan pembacaan ke riwayat (melingkar)
  riwayat[posisi] = heartRate;
  posisi = (posisi + 1) % 3;
  if (jumlahData < 3) jumlahData++;

  if (jumlahData < 3) {          // data belum cukup
    validHeartRate = 0;
    return;
  }

  // Cari nilai terkecil, terbesar, dan tengah (median) dari 3 data
  int32_t terkecil = min(riwayat[0], min(riwayat[1], riwayat[2]));
  int32_t terbesar = max(riwayat[0], max(riwayat[1], riwayat[2]));
  int32_t tengah = riwayat[0] + riwayat[1] + riwayat[2] - terkecil - terbesar;

  // Kalau pembacaan masih loncat-loncat, jangan dipakai dulu
  if (min(tengah - terkecil, terbesar - tengah) > 10) {
    validHeartRate = 0;
    return;
  }
  heartRate = tengah;   // Pakai nilai median sebagai BPM final
}


// ======================= HITUNG BPM =======================
// ===== Hitung BPM: filter + autocorrelation =====
#define FS 25.0f      // sample rate efektif: 100 Hz / rata-rata 4
#define LAG_MIN 8     // sekitar 188 BPM (pergeseran terkecil yang dicari)
#define LAG_MAX 33    // sekitar 45 BPM (pergeseran terbesar yang dicari)

bool hitungBPM(const uint32_t *data, int32_t *bpm) {
  float halus[BUFFER_SIZE];   // Sinyal setelah low-pass
  float x[BUFFER_SIZE];       // Sinyal setelah high-pass (siap dianalisis)

  // 1. Low-pass: rata-rata 3 sampel untuk buang noise cepat
  for (int i = 0; i < BUFFER_SIZE; i++) {
    int a = max(i - 1, 0);
    int b = min(i + 1, BUFFER_SIZE - 1);
    halus[i] = ((float)data[a] + (float)data[i] + (float)data[b]) / 3.0f;
  }

  // 2. High-pass 2 kali: buang DC dan goyangan lambat (tekanan jari, napas)
  for (int i = 0; i < BUFFER_SIZE; i++) x[i] = halus[i];

  for (int ulang = 0; ulang < 2; ulang++) {
    memcpy(halus, x, sizeof(x));
    for (int i = 0; i < BUFFER_SIZE; i++) {
      // Kurangi sinyal dengan rata-rata lokal (jendela 17 sampel)
      int a = max(i - 8, 0);
      int b = min(i + 8, BUFFER_SIZE - 1);
      float total = 0;
      for (int j = a; j <= b; j++) total += halus[j];
      x[i] = halus[i] - total / (b - a + 1);
    }
  }

  // 3. Autocorrelation: seberapa mirip sinyal dengan dirinya yang digeser
  float r[LAG_MAX + 2];
  for (int lag = LAG_MIN - 1; lag <= LAG_MAX + 1; lag++) {
    float xy = 0, xx = 0, yy = 0;
    for (int i = 0; i + lag < BUFFER_SIZE; i++) {
      xy += x[i] * x[i + lag];                  // Korelasi silang
      xx += x[i] * x[i];                        // Energi sinyal asli
      yy += x[i + lag] * x[i + lag];            // Energi sinyal tergeser
    }
    r[lag] = (xx > 0 && yy > 0) ? xy / sqrtf(xx * yy) : 0;   // Hasil dinormalisasi (-1 s.d. 1)
  }

  // Cari puncak korelasi tertinggi di rentang lag yang diizinkan
  float tertinggi = 0;
  for (int lag = LAG_MIN; lag <= LAG_MAX; lag++) {
    if (r[lag] > r[lag - 1] && r[lag] >= r[lag + 1] && r[lag] > tertinggi) {
      tertinggi = r[lag];
    }
  }
  if (tertinggi < 0.4f) return false;   // tidak ada pola denyut yang jelas

  // 4. Ambil puncak kuat PERTAMA, supaya tidak kebaca setengah BPM
  for (int lag = LAG_MIN; lag <= LAG_MAX; lag++) {
    if (r[lag] > r[lag - 1] && r[lag] >= r[lag + 1] && r[lag] >= 0.8f * tertinggi) {
      // Interpolasi supaya hasilnya lebih halus
      float bawah = r[lag - 1] - 2 * r[lag] + r[lag + 1];
      float geser = (bawah != 0) ? 0.5f * (r[lag - 1] - r[lag + 1]) / bawah : 0;
      *bpm = lroundf(60.0f * FS / (lag + geser));   // Ubah lag (sampel) menjadi BPM
      return true;
    }
  }
  return false;
}


// ======================= HITUNG SpO2 =======================
// ===== Hitung SpO2: perbandingan denyut cahaya merah dan IR =====
// Besar denyut (AC) dibagi rata-rata sinyal (DC)
float rasioDenyut(const uint32_t *data) {
  // Hitung komponen DC (rata-rata seluruh buffer)
  float dc = 0, kuadrat = 0;
  for (int i = 0; i < BUFFER_SIZE; i++) dc += data[i];
  dc /= BUFFER_SIZE;

  // Hitung komponen AC (RMS dari sinyal dikurangi rata-rata lokal)
  for (int i = 0; i < BUFFER_SIZE; i++) {
    int a = max(i - 8, 0);
    int b = min(i + 8, BUFFER_SIZE - 1);
    float total = 0;
    for (int j = a; j <= b; j++) total += data[j];
    float ac = data[i] - total / (b - a + 1);
    kuadrat += ac * ac;
  }
  return sqrtf(kuadrat / BUFFER_SIZE) / dc;   // Rasio AC/DC
}

bool hitungSpO2(const uint32_t *red, const uint32_t *ir, int32_t *hasil) {
  float acIR = rasioDenyut(ir);
  if (acIR <= 0) return false;

  // R = rasio (AC/DC merah) terhadap (AC/DC IR)
  float R = rasioDenyut(red) / acIR;
  if (R < 0.2f || R > 1.8f) return false;   // R di luar rentang wajar = data tidak dipercaya

  // Rumus kalibrasi yang sama dengan library Maxim
  int32_t nilai = lroundf(-45.060f * R * R + 30.354f * R + 94.845f);
  if (nilai < 70) return false;             // SpO2 di bawah 70% dianggap tidak valid

  *hasil = min(nilai, (int32_t)100);        // Batasi maksimal 100%
  return true;
}


// ======================= UPDATE SENSOR =======================
// Satu siklus pembacaan: ambil data baru, hitung BPM & SpO2
void updateSensor() {
  // Geser data lama, ambil 25 sampel baru (sekitar 1 detik)
  for (int i = 25; i < BUFFER_SIZE; i++) {
    redBuffer[i - 25] = redBuffer[i];
    irBuffer[i - 25] = irBuffer[i];
  }
  ambilSampel(BUFFER_SIZE - 25);

  // Hitung hanya kalau seluruh buffer berisi data saat jari menempel
  for (int i = 0; i < BUFFER_SIZE; i++) {
    if (irBuffer[i] < batasIR) {
      validHeartRate = 0;
      validSpO2 = 0;
      jumlahData = 0;            // reset filter saat jari dilepas
      posisi = 0;
      return;
    }
  }

  // Hitung BPM dari sinyal IR
  validHeartRate = hitungBPM(irBuffer, &heartRate);
  // SpO2 hanya dihitung kalau pola denyutnya jelas
  validSpO2 = validHeartRate && hitungSpO2(redBuffer, irBuffer, &spo2);
  saringBPM();   // Haluskan BPM dengan filter median

  // Layar hanya diganti kalau ada nilai baru yang valid
  if (validHeartRate) tampilBPM = heartRate;
  if (validSpO2) tampilSpO2 = spo2;

  // Cetak hasil ke Serial Monitor untuk debugging
  Serial.print("IR: ");
  Serial.print(irBuffer[BUFFER_SIZE - 1]);
  Serial.print(" | BPM: ");
  Serial.print(validHeartRate ? String(heartRate) : String("tidak valid"));
  Serial.print(" | SpO2: ");
  Serial.println(validSpO2 ? String(spo2) + " %" : String("tidak valid"));
}


// ======================= KONTROL LED =======================

// Matikan LED hijau/kuning/merah dan indikator LED virtual di Blynk.
// LED biru TIDAK ikut dimatikan: ia menandakan sistem sedang menyala.
void matikanLed() {
  digitalWrite(LED_RED, LOW);
  digitalWrite(LED_GREEN, LOW);
  digitalWrite(LED_YELLOW, LOW);

  Blynk.virtualWrite(V6, 0);   // LED virtual merah
  Blynk.virtualWrite(V7, 0);   // LED virtual kuning
  Blynk.virtualWrite(V5, 0);   // LED virtual hijau
}


// ======================= CEK DETAK JANTUNG =======================
// Menyalakan LED sesuai status dan mengirim WA jika abnormal
void cekDetakJantung() {
  // Kalau BPM belum valid, matikan semua indikator
  if (!validHeartRate) {
    matikanLed();
    return;
  }

  // Klasifikasi detak jantung
  bool cepat = heartRate > BATAS_CEPAT;   // untuk tes, ganti BATAS_CEPAT jadi 60
  bool lambat = heartRate < BATAS_LAMBAT;

  // Nyalakan LED fisik sesuai kondisi
  digitalWrite(LED_RED, cepat);
  digitalWrite(LED_YELLOW, lambat);
  digitalWrite(LED_GREEN, !cepat && !lambat);

  // Samakan LED virtual di aplikasi Blynk
  Blynk.virtualWrite(V6, cepat);
  Blynk.virtualWrite(V7, lambat);
  Blynk.virtualWrite(V5, !cepat && !lambat);

  Serial.println("Cek BPM " + String(heartRate) + (cepat ? " = CEPAT" : lambat ? " = LAMBAT" : " = NORMAL"));

  // Normal -> tidak perlu kirim notifikasi
  if (!cepat && !lambat) return;

  // Abnormal, tapi WA terakhir belum lewat 1 menit -> tahan dulu
  if (pernahKirim && millis() - timerKirim < jedaKirim) {
    Serial.println("Abnormal, tapi masih jeda antar WA");
    return;
  }

  // Susun isi pesan WhatsApp
  String pesan = cepat ? "Detak jantung terlalu cepat!!" : "Detak jantung terlalu lambat!!";
  pesan += "\nBPM: " + String(heartRate);
  pesan += "\nSpO2: " + (validSpO2 ? String(spo2) + "%" : String("tidak terbaca"));

  Serial.println("Mengirim WA...");
  kirimWhatsApp(pesan);
  timerKirim = millis();   // Catat waktu kirim untuk logika jeda
  pernahKirim = true;
}


// ======================= MODE MANUAL / SIMULASI =======================

// Terapkan nilai simulasi: layar, LED, dan WhatsApp
void terapkanSimulasi() {
  int jenis = jenisManual();
  bool ada = bpmManual > 0;   // 0 = belum ada pembacaan

  // Pakai nilai simulasi (BPM dari V9, SpO2 dari V10) sebagai nilai yang ditampilkan
  tampilBPM = bpmManual;
  tampilSpO2 = ada ? spo2Manual : 0;

  // Nyalakan LED sesuai jenis simulasi
  digitalWrite(LED_GREEN, ada && jenis == 0);
  digitalWrite(LED_YELLOW, ada && jenis == 1);
  digitalWrite(LED_RED, ada && jenis == 2);

  // Samakan LED virtual di Blynk
  Blynk.virtualWrite(V5, ada && jenis == 0);
  Blynk.virtualWrite(V7, ada && jenis == 1);
  Blynk.virtualWrite(V6, ada && jenis == 2);

  displayResult();   // Perbarui layar OLED

  // WA hanya dikirim saat berpindah ke lambat / cepat, bukan tiap nilai berubah
  int jenisKirim = ada ? jenis : 0;
  if (jenisKirim != 0 && jenisKirim != jenisTerakhirWA) {
    String pesan = "[SIMULASI DEMO]\n";   // Penanda bahwa ini bukan data asli
    pesan += jenisKirim == 2 ? "Detak jantung terlalu cepat!!" : "Detak jantung terlalu lambat!!";
    pesan += "\nBPM: " + String(tampilBPM);
    pesan += "\nSpO2: " + String(tampilSpO2) + "%";
    kirimWhatsApp(pesan);
  }
  jenisTerakhirWA = jenisKirim;   // Ingat jenis terakhir agar tidak kirim berulang
}

// Dijalankan terus-menerus selama mode manual aktif
void jalankanManual() {
  Blynk.run();   // Jaga koneksi Blynk & terima perubahan slider

  // Pertama masuk manual langsung jalan, geseran slider ditunggu sampai berhenti
  if (!sedangManual || (manualBerubah && millis() - timerUbah >= tungguSlider)) {
    sedangManual = true;
    manualBerubah = false;
    terapkanSimulasi();
  }

  // Hati deg-degan sesuai BPM simulasi
  if (tampilBPM > 0) {
    bool besar = (millis() % (60000UL / tampilBPM)) < 180;
    if (besar != hatiBesar) {
      hatiBesar = besar;
      displayResult();
    }
  }

  // Kirim ke Blynk tiap 1 detik
  if (millis() - timerManual >= 1000) {
    timerManual = millis();
    Blynk.virtualWrite(V2, tampilBPM);    // Gauge BPM
    Blynk.virtualWrite(V4, tampilSpO2);   // Gauge SpO2
  }

  // Kirim ke Google Sheets tiap 10 detik
  if (tampilBPM > 0 && millis() - timerSheet >= jedaSheet) {
    timerSheet = millis();
    kirimKeSheet(tampilBPM, tampilSpO2, true);
  }
}

// Bersihkan sisa simulasi, lalu mulai pengukuran biasa
void kembaliKeAuto() {
  // Reset semua variabel yang berhubungan dengan simulasi & pengukuran lama
  sedangManual = false;
  jenisTerakhirWA = 0;
  matikanLed();
  tampilBPM = 0;
  tampilSpO2 = 0;
  validHeartRate = 0;
  validSpO2 = 0;
  jumlahData = 0;
  posisi = 0;
  hitungAbnormal = 0;
  timerFinger = 0;
  layarHasil = false;

  // Tampilkan pesan peralihan sambil menyiapkan sensor
  state = WELCOME;
  tampilDua("Mode auto", "Tunggu...");
  sensor.clearFIFO();   // Kosongkan data lama di sensor
  ambilSampel(0);       // Isi ulang buffer dari awal

  // Lanjut ke layar menunggu jari
  mulaiTungguJari();
}


// ======================= SETUP =======================
// Dijalankan sekali saat ESP32 menyala
void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);     // I2C (SDA=21, SCL=22) dipakai bersama oleh sensor dan OLED

  // Atur pin LED sebagai output dan matikan semuanya
  pinMode(LED_RED, OUTPUT);
  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_YELLOW, OUTPUT);
  pinMode(LED_BLUE, OUTPUT);
  digitalWrite(LED_BLUE, LOW);
  matikanLed();

  // Inisialisasi OLED, lalu tampilkan sapaan
  if (!display.begin(i2c_Address, true)) {
    Serial.println("OLED tidak ditemukan!");
  }
  displayWelcome();

  // Inisialisasi sensor; kalau gagal, program berhenti di sini
  if (!sensor.begin(Wire, I2C_SPEED_FAST)) {
    Serial.println("Sensor MAX30102 tidak ditemukan!");
    tampilDua("Sensor MAX30102", "tidak ditemukan!");
    while (1) delay(100);
  }
  // kecerahan, sample average, mode (red+IR), sample rate, pulse width, ADC range
  sensor.setup(60, 4, 2, 100, 411, 4096);

  // Inisialisasi selesai -> LED biru menyala (sesuai flowchart)
  digitalWrite(LED_BLUE, HIGH);

  // Sambungkan WiFi lewat WiFiManager, lalu jalankan Blynk
  tampilDua("Menghubungkan WiFi", "AP: Fonnte-ESP32");
  wifiManager.setConfigPortalTimeout(120);   // nyerah setelah 2 menit

  if (wifiManager.autoConnect("Fonnte-ESP32", "fonnte123")) {
    // Berhasil: lanjut hubungkan ke server Blynk
    Serial.println("WiFi berhasil terhubung!");
    Serial.println(WiFi.localIP());
    Blynk.config(BLYNK_AUTH_TOKEN);
    Blynk.connect(5000);   // Coba tersambung maksimal 5 detik

  } else {
    Serial.println("WiFi gagal terhubung!");
  }

  // Siapkan sensor: kosongkan FIFO dan isi buffer awal
  tampilDua("Menyiapkan sensor", "Tunggu...");
  sensor.clearFIFO();
  ambilSampel(0);
  Serial.println("Sensor siap");

  // Tampilkan sapaan lalu mulai hitung waktu tampilnya
  displayWelcome();
  timerWelcome = millis();
}


// ======================= LOOP UTAMA =======================
// Dijalankan berulang terus-menerus
void loop() {

  // Kalau Blynk putus, otomatis balik ke auto
  if (!Blynk.connected()) modeManual = false;

  // Mode manual aktif: jalankan simulasi, lewati pengukuran sensor
  if (modeManual) {
    jalankanManual();
    return;
  }
  // Baru keluar dari mode manual: bersihkan sisa simulasi dulu
  if (sedangManual) {
    kembaliKeAuto();
    return;
  }

  // ----- Mode auto: baca sensor -----
  updateSensor();
  if (modeManual) return;   // mode diganti saat sedang mengambil sampel
  bool finger = irBuffer[BUFFER_SIZE - 1] >= batasIR;   // Apakah jari masih menempel?

  // Kirim BPM & SpO2 valid ke Blynk
  if (Blynk.connected() && validHeartRate) {
    Blynk.virtualWrite(V2, heartRate);
    if (validSpO2) Blynk.virtualWrite(V4, spo2);
  }

  // Kirim ke Google Sheets tiap 10 detik, hanya kalau pembacaan valid
  if (validHeartRate && millis() - timerSheet >= jedaSheet) {
    timerSheet = millis();
    kirimKeSheet(heartRate, validSpO2 ? spo2 : 0, false);
  }

  // ----- Alur tampilan berdasarkan state -----
  switch (state) {
    case WELCOME:
      // Setelah 2 detik, pindah ke layar "tempelkan jari"
      if (millis() - timerWelcome >= welcomeDelay) {
        mulaiTungguJari();
      }
      break;

    case WAIT_FINGER:
      // pindah ke MEASURING dan layar "Tidak ada sentuhan" ditangani updateAnimasi()
      break;

    case MEASURING:
      if (finger) {
        // Jari masih menempel
        timerFinger = 0;
        // tahan layar "Jangan bergerak" minimal 1 detik
        if (millis() - timerUkur >= 1000) {
          displayResult();       // Tampilkan hasil
          cekDetakJantung();     // Atur LED & kirim WA bila abnormal
        }
      } else {
        // Jari terlepas: bersihkan indikator dan nilai lama
        matikanLed();
        hitungAbnormal = 0;
        tampilBPM = 0;              // jari dilepas, hapus nilai lama
        tampilSpO2 = 0;
        // Mulai hitung berapa lama jari lepas; kalau 5 detik, kembali ke layar tunggu
        if (timerFinger == 0) timerFinger = millis();
        if (millis() - timerFinger >= fingerDelay) {
          timerFinger = 0;
          mulaiTungguJari();
        }
      }
      break;
  }
}