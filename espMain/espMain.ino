#include <WiFiManager.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Ticker.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <EEPROM.h>
#include <time.h>

// ---------- LCD ----------
LiquidCrystal_I2C lcd(0x27, 16, 2); // ganti 0x27 kalau alamat beda

// ---------- Pin Relay ----------
#define RELAY_POMPA     13
#define RELAY_SOLENOID  14
#define RELAY_GELOMBANG 27
#define PIR_PIN         23

// ---------- Endpoint ----------
const char* endpointURL = "https://10.35.72.167:3000/api/deteksi";

// ---------- EEPROM ----------
#define EEPROM_SIZE 8
#define ADDR_LAST_AKTIVASI 0

// ---------- NTP ----------
const char* ntpServer = "pool.ntp.org";
const long  gmtOffset_sec = 7 * 3600; // WIB (UTC+7)
const int   daylightOffset_sec = 0;

// ---------- Ticker ----------
Ticker pirTicker, selesaiPirTicker;
Ticker detectTicker, serialTicker, mainScreenTicker, jadwalCekTicker, matikanJadwalTicker;
Ticker wifiWatchTicker;

WiFiManager wm;

// ---------- Status umum ----------
bool sedangProsesPIR = false;
bool statusGelombang = false;
bool tikusTerdeteksi = false;

bool statusPompa = false;
bool statusSolenoid = false;
bool sedangAktifJadwal = false;
time_t lastAktivasi = 0;

int tampilanKe = 0; // NEW: 0 = status relay, 1 = jam, 2 = terakhir semprot

bool wifiSiap = false; // true HANYA setelah WiFi connect sukses

// ================= EEPROM helper =================
time_t bacaLastAktivasi() {
  time_t waktu;
  EEPROM.get(ADDR_LAST_AKTIVASI, waktu);
  return waktu;
}

// ================= Reset WiFiManager (MANUAL ONLY, lewat Serial "reset") =================
void resetWiFiManager(const char* alasan) {
  Serial.print("Reset WiFiManager karena: ");
  Serial.println(alasan);
  wm.resetSettings();
  delay(500);
  ESP.restart();
}

// ================= Cek input Serial =================
void cekSerialInput() {
  if (Serial.available() > 0) {
    String input = Serial.readStringUntil('\n');
    input.trim();
    input.toLowerCase();
    if (input == "reset") {
      resetWiFiManager("perintah manual dari Serial");
    }
  }
}

// ================= LCD: Boot loading bar (BLOCKING, di setup() langsung) =================
void tampilkanBootBar() {
  for (int progress = 0; progress <= 100; progress += 10) {
    lcd.setCursor(0, 0);
    lcd.print("Booting System..");
    lcd.setCursor(0, 1);

    int jumlahBar = map(progress, 0, 100, 0, 16);
    for (int i = 0; i < jumlahBar; i++) lcd.print((char)255);
    for (int i = jumlahBar; i < 16; i++) lcd.print(" ");

    delay(200);
    yield();
  }
}

// ================= WiFi: nunggu SELAMANYA sampai connect, tanpa restart =================
void mulaiWiFi() {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Connecting WiFi");
  lcd.setCursor(0, 1);
  lcd.print("Setup: 192.168.4.1");

  Serial.println("Menghubungkan ke WiFi...");
  Serial.println("Kalau belum ada WiFi tersimpan, connect HP/laptop ke AP 'RatDetect-Setup'");
  Serial.println("lalu buka browser ke 192.168.4.1 untuk setting WiFi.");
  Serial.println("(Ketik 'reset' kapan saja untuk hapus WiFi tersimpan)");

  while (!wm.autoConnect("RatDetect-Setup")) {
    Serial.println("Belum connect, menunggu input WiFi di portal...");
    lcd.setCursor(0, 1);
    lcd.print("Menunggu WiFi..  ");
    delay(1000);
    yield();
  }

  wifiSiap = true;

  Serial.println("WiFi connected!");
  Serial.println(WiFi.localIP());

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("WiFi: " + WiFi.SSID());
  lcd.setCursor(0, 1);
  lcd.print(WiFi.localIP().toString());
  delay(2500);

  wifiWatchTicker.attach(2.0, pantauWiFi);

  mulaiCekBackend();
}

// ================= Pantau WiFi terus-menerus (tanpa restart) =================
void pantauWiFi() {
  if (WiFi.status() != WL_CONNECTED) {
    if (wifiSiap) {
      Serial.println("WiFi terputus! Menghentikan semua proses...");
      wifiSiap = false;

      digitalWrite(RELAY_POMPA, LOW);
      digitalWrite(RELAY_SOLENOID, LOW);
      digitalWrite(RELAY_GELOMBANG, LOW);
      statusPompa = false;
      statusSolenoid = false;
      statusGelombang = false;

      lcd.clear();
      lcd.setCursor(0, 0);
      lcd.print("WiFi Terputus!");
      lcd.setCursor(0, 1);
      lcd.print("Menunggu ulang..");
    }
  } else {
    wifiSiap = true;
  }
}

// ================= Cek koneksi backend =================
void mulaiCekBackend() {
  if (!wifiSiap) return;

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Connecting to");
  lcd.setCursor(0, 1);
  lcd.print("Backend Server..");

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.begin(client, endpointURL);
  int httpCode = http.GET();
  http.end();

  lcd.clear();
  lcd.setCursor(0, 0);
  if (httpCode > 0) {
    lcd.print("Backend: OK");
    lcd.setCursor(0, 1);
    lcd.print("Code: " + String(httpCode));
  } else {
    lcd.print("Backend: GAGAL");
    lcd.setCursor(0, 1);
    lcd.print("Cek koneksi!");
  }
  delay(2000);

  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);

  lcd.clear();
  pirTicker.attach(0.2, cekPIR);
  detectTicker.attach(10.0, kirimDeteksiTikus);
  mainScreenTicker.attach(4.0, gantiTampilanUtama);
  jadwalCekTicker.attach(60.0, cekJadwalPompaSolenoid);

  cekJadwalPompaSolenoid();
}

// ================= Tampilan utama (3 layar bergantian) =================
void gantiTampilanUtama() {
  if (!wifiSiap) return;

  tampilanKe = (tampilanKe + 1) % 3; // NEW: siklus 0 -> 1 -> 2 -> 0

  switch (tampilanKe) {
    case 0:
      tampilkanStatusLCD();
      break;
    case 1:
      tampilkanJamLCD();
      break;
    case 2:
      tampilkanTerakhirSemprotLCD();
      break;
  }
}

void tampilkanStatusLCD() {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("PMP:");
  lcd.print(statusPompa ? "ON " : "OFF");
  lcd.print(" SOLE:");
  lcd.print(statusSolenoid ? "ON" : "OFF");

  lcd.setCursor(0, 1);
  lcd.print("SPKR:");
  lcd.print(statusGelombang ? "ON " : "OFF");
  lcd.print(" RAT:");
  lcd.print(tikusTerdeteksi ? "YES" : "NO");
}

void tampilkanJamLCD() {
  struct tm timeinfo;
  lcd.clear();
  lcd.setCursor(0, 0);
  if (!getLocalTime(&timeinfo)) {
    lcd.print("Waktu: N/A");
    return;
  }
  char bufTanggal[17];
  char bufJam[17];
  strftime(bufTanggal, sizeof(bufTanggal), "Tgl: %d/%m/%Y", &timeinfo);
  strftime(bufJam, sizeof(bufJam), "Jam: %H:%M:%S", &timeinfo);
  lcd.print(bufTanggal);
  lcd.setCursor(0, 1);
  lcd.print(bufJam);
}

// NEW: tampilan terakhir kali pompa/solenoid nyemprot (dari EEPROM)
void tampilkanTerakhirSemprotLCD() {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Semprot Terakhir");
  lcd.setCursor(0, 1);

  if (lastAktivasi == 0) {
    lcd.print("Belum pernah");
    return;
  }

  struct tm* waktuInfo = localtime(&lastAktivasi);
  char buf[17];
  strftime(buf, sizeof(buf), "%d/%m %H:%M", waktuInfo);
  lcd.print(buf);
}

// ================= PIR -> Gelombang =================
void selesaiPIR() {
  digitalWrite(RELAY_GELOMBANG, LOW);
  statusGelombang = false;
  sedangProsesPIR = false;
  Serial.println("Gelombang mati, PIR siap deteksi lagi.");
}

void mulaiPIR() {
  sedangProsesPIR = true;
  tikusTerdeteksi = true;

  digitalWrite(RELAY_GELOMBANG, HIGH);
  statusGelombang = true;
  Serial.println("PIR mendeteksi gerakan! Gelombang aktif.");

  selesaiPirTicker.once(20.0, selesaiPIR);
}

void cekPIR() {
  if (!wifiSiap) return;
  if (sedangProsesPIR) return;
  if (digitalRead(PIR_PIN) == HIGH) {
    mulaiPIR();
  }
}

// ================= Jadwal Pompa & Solenoid =================
void matikanJadwal() {
  digitalWrite(RELAY_POMPA, LOW);
  digitalWrite(RELAY_SOLENOID, LOW);
  statusPompa = false;
  statusSolenoid = false;
  sedangAktifJadwal = false;

  time_t sekarang;
  time(&sekarang);
  lastAktivasi = sekarang;
  EEPROM.put(ADDR_LAST_AKTIVASI, lastAktivasi);
  EEPROM.commit();

  Serial.println("Jadwal pompa/solenoid selesai. Last semprot disimpan, cooldown dimulai.");
}

void aktifkanJadwal() {
  if (!wifiSiap) return;

  digitalWrite(RELAY_POMPA, HIGH);
  digitalWrite(RELAY_SOLENOID, HIGH);
  statusPompa = true;
  statusSolenoid = true;
  sedangAktifJadwal = true;

  Serial.println("Pompa & Solenoid AKTIF (jadwal 15 menit dimulai)");

  matikanJadwalTicker.once(10.0, matikanJadwal); // versi testing: 10 detik (asli: 15.0 * 60.0)
}

void cekJadwalPompaSolenoid() {
  if (!wifiSiap) return;
  if (sedangAktifJadwal) return;

  time_t sekarang;
  time(&sekarang);

  if (sekarang < 100000) return;

  double selisihDetik = difftime(sekarang, lastAktivasi);
  double tujuhHariDetik = 60.0; // versi testing: 60 detik (asli: 7.0 * 24.0 * 3600.0)

  if (lastAktivasi == 0 || selisihDetik >= tujuhHariDetik) {
    aktifkanJadwal();
  }
}

// ================= Kirim payload =================
void kirimDeteksiTikus() {
  if (!wifiSiap || WiFi.status() != WL_CONNECTED) return;

  String sGelombang = statusGelombang ? "aktif" : "mati";

  // NEW: format waktu terakhir semprot buat payload
  String sLastSemprot = "belum_pernah";
  if (lastAktivasi != 0) {
    struct tm* waktuInfo = localtime(&lastAktivasi);
    char buf[25];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", waktuInfo);
    sLastSemprot = String(buf);
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.begin(client, endpointURL);
  http.addHeader("Content-Type", "application/json");

  String payload = "{";
  payload += "\"device\":\"ratdetect\",";
  payload += "\"rat_detected\":";
  payload += tikusTerdeteksi ? "true" : "false";
  payload += ",\"relay_gelombang\":\"" + sGelombang + "\"";
  payload += ",\"last_semprot\":\"" + sLastSemprot + "\"";
  payload += "}";

  int httpCode = http.POST(payload);

  if (httpCode > 0) {
    Serial.printf("Payload terkirim, HTTP code: %d\n", httpCode);
  } else {
    Serial.printf("Error kirim payload: %s\n", http.errorToString(httpCode).c_str());
  }

  http.end();

  if (!sedangProsesPIR) {
    tikusTerdeteksi = false;
  }
}

// ================= Setup & Loop =================
void setup() {
  Serial.begin(115200);
  EEPROM.begin(EEPROM_SIZE);

  pinMode(RELAY_POMPA, OUTPUT);
  pinMode(RELAY_SOLENOID, OUTPUT);
  pinMode(RELAY_GELOMBANG, OUTPUT);
  pinMode(PIR_PIN, INPUT);
  digitalWrite(RELAY_POMPA, LOW);
  digitalWrite(RELAY_SOLENOID, LOW);
  digitalWrite(RELAY_GELOMBANG, LOW);

  lastAktivasi = bacaLastAktivasi();

  lcd.init();
  lcd.backlight();

  serialTicker.attach(0.2, cekSerialInput);

  tampilkanBootBar();
  mulaiWiFi();
}

void loop() {
  // kosong — sisanya dihandle Ticker (async), boot & WiFi sudah selesai di setup()
}