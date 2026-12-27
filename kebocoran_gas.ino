#define BLYNK_TEMPLATE_ID "TMPL6Rs7-g6I5"
#define BLYNK_TEMPLATE_NAME "GASGUARD IoT MINI"
#define BLYNK_AUTH_TOKEN "ISI_TOKEN_BLYNK"

#define BLYNK_PRINT Serial

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <BlynkSimpleEsp32.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <time.h>

// ==================================================
// 1. WIFI
// ==================================================

char ssid[] = "ISI_NAMA_WIFI";
char pass[] = "ISI_PASSWORD_WIFI";

// ==================================================
// 2. TELEGRAM
// ==================================================

const char* BOT_TOKEN = "ISI_TOKEN_TELEGRAM";

// ==================================================
// 3. SERVER WEB ANALYTICS + WHATSAPP
// ==================================================

// Ganti dengan IPv4 laptop yang menjalankan Flask
const char* SERVER_IP = "ISI_IP_SERVER";

const uint16_t SERVER_PORT = 5000;

// Harus sama dengan GASGUARD_DASHBOARD_KEY
// di server Python
const char* HISTORY_KEY =
  "ISI_KUNCI_DASHBOARD";

// Harus sama dengan GASGUARD_DEVICE_KEY
// di server Python
const char* WHATSAPP_KEY =
  "ISI_KUNCI_WHATSAPP";

// ==================================================
// 4. PIN ESP32
// ==================================================

#define MQ5_PIN 27
#define BUZZER_PIN 26

// Kebanyakan modul MQ-5 digital aktif LOW
#define GAS_DETECTED LOW

// ==================================================
// 5. KONFIGURASI
// ==================================================

const unsigned long DETEKSI_MS = 3000;
const unsigned long NORMAL_MS = 5000;
const unsigned long RETRY_TELEGRAM = 30000;

const int MAX_PENERIMA = 20;
const int JUMLAH_LOG = 10;

const int MAX_ANTREAN = 12;

const unsigned long JEDA_HISTORY_MS = 3000;
const unsigned long RETRY_WHATSAPP = 30000;

BlynkTimer timer;
Preferences prefs;

// ==================================================
// 6. STATUS SISTEM
// ==================================================

bool simulasi = false;
bool alarmSensor = false;
bool alarmAktif = false;

bool blynkTerkirim = false;
bool telegramTerkirim = false;
bool whatsappTerkirim = false;

bool wifiSebelumnya = false;

unsigned long mulaiBahaya = 0;
unsigned long mulaiNormal = 0;
unsigned long waktuTelegram = 0;

unsigned long terakhirCobaHistory = 0;
unsigned long terakhirCobaWA = 0;

String daftarChat[MAX_PENERIMA];
int jumlahPenerima = 0;

long lastUpdateId = 0;

// ==================================================
// 7. ANTREAN RIWAYAT KE WEBSITE
// ==================================================

String antreanJenis[MAX_ANTREAN];
String antreanCatatan[MAX_ANTREAN];

int headAntrean = 0;
int jumlahAntrean = 0;

void antreKejadianWeb(
  const String& jenis,
  const String& catatan
) {

  if (jumlahAntrean == MAX_ANTREAN) {

    headAntrean =
      (headAntrean + 1) % MAX_ANTREAN;

    jumlahAntrean--;

    Serial.println(
      "Antrean penuh, catatan terlama diganti"
    );
  }

  int posisi =
    (headAntrean + jumlahAntrean) % MAX_ANTREAN;

  antreanJenis[posisi] = jenis;
  antreanCatatan[posisi] = catatan;

  jumlahAntrean++;
}

// ==================================================
// 8. KIRIM RIWAYAT KE DASHBOARD WEB
// ==================================================

void prosesAntreanWeb() {

  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  if (jumlahAntrean == 0) {
    return;
  }

  if (String(HISTORY_KEY).startsWith("ISI_")) {
    return;
  }

  if (
    terakhirCobaHistory != 0 &&
    millis() - terakhirCobaHistory <
    JEDA_HISTORY_MS
  ) {
    return;
  }

  terakhirCobaHistory = millis();

  HTTPClient http;
  http.setTimeout(2500);

  String url = "http://";
  url += SERVER_IP;
  url += ":";
  url += String(SERVER_PORT);
  url += "/api/events";

  if (!http.begin(url)) {
    return;
  }

  http.addHeader(
    "Content-Type",
    "application/json"
  );

  http.addHeader(
    "X-Gasguard-Key",
    HISTORY_KEY
  );

  DynamicJsonDocument doc(512);

  doc["type"] = antreanJenis[headAntrean];
  doc["note"] = antreanCatatan[headAntrean];

  String payload;
  serializeJson(doc, payload);

  int status = http.POST(payload);

  http.end();

  Serial.print("Dashboard HTTP: ");
  Serial.println(status);

  if (status == 201) {

    headAntrean =
      (headAntrean + 1) % MAX_ANTREAN;

    jumlahAntrean--;
  }
}

// ==================================================
// 9. NOTIFIKASI WHATSAPP
// ==================================================

void cekWhatsApp() {

  if (!alarmAktif || whatsappTerkirim) {
    return;
  }

  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  if (String(WHATSAPP_KEY).startsWith("ISI_")) {
    return;
  }

  if (
    terakhirCobaWA != 0 &&
    millis() - terakhirCobaWA < RETRY_WHATSAPP
  ) {
    return;
  }

  terakhirCobaWA = millis();

  HTTPClient http;
  http.setTimeout(2500);

  String url = "http://";
  url += SERVER_IP;
  url += ":";
  url += String(SERVER_PORT);
  url += "/gasguard/alert";

  if (!http.begin(url)) {
    return;
  }

  http.addHeader(
    "Content-Type",
    "application/json"
  );

  http.addHeader(
    "X-Device-Key",
    WHATSAPP_KEY
  );

  int status = http.POST(
    "{\"status\":\"BAHAYA\"}"
  );

  http.end();

  Serial.print("WhatsApp HTTP: ");
  Serial.println(status);

  if (status == 202 || status == 429) {
    whatsappTerkirim = true;
  }
}

// ==================================================
// 10. WAKTU OTOMATIS WIB
// ==================================================

String waktuSekarang() {

  struct tm waktu;

  if (
    getLocalTime(&waktu, 100) &&
    waktu.tm_year >= 124
  ) {

    char buffer[24];

    strftime(
      buffer,
      sizeof(buffer),
      "%d-%m-%Y %H:%M:%S",
      &waktu
    );

    return String(buffer) + " WIB";
  }

  return "Waktu belum tersinkron";
}

// ==================================================
// 11. RIWAYAT KEJADIAN OTOMATIS
// ==================================================

void catatKejadian(const String& kejadian) {

  int indeks = prefs.getInt("logNext", 0);
  int jumlah = prefs.getInt("logCount", 0);

  String catatan =
    waktuSekarang() + " | " + kejadian;

  String kunci = "log" + String(indeks);

  prefs.putString(
    kunci.c_str(),
    catatan
  );

  indeks = (indeks + 1) % JUMLAH_LOG;

  if (jumlah < JUMLAH_LOG) {
    jumlah++;
  }

  prefs.putInt("logNext", indeks);
  prefs.putInt("logCount", jumlah);

  Serial.println("[RIWAYAT] " + catatan);

  // Kirim event penting ke dashboard web

  if (kejadian == "SIMULASI ALARM AKTIF") {

    antreKejadianWeb(
      "alarm_on",
      "SIMULASI - " + catatan
    );

  } else if (
    kejadian == "ALARM BAHAYA AKTIF"
  ) {

    antreKejadianWeb(
      "alarm_on",
      "SENSOR - " + catatan
    );

  } else if (
    kejadian == "KONDISI KEMBALI NORMAL"
  ) {

    antreKejadianWeb(
      "alarm_off",
      catatan
    );

  } else if (
    kejadian == "WI-FI TERSAMBUNG"
  ) {

    antreKejadianWeb(
      "wifi_on",
      catatan
    );

  } else if (
    kejadian == "WI-FI TERPUTUS"
  ) {

    antreKejadianWeb(
      "wifi_off",
      catatan
    );

  } else if (
    kejadian ==
    "PERANGKAT DINYALAKAN / SISTEM MULAI"
  ) {

    antreKejadianWeb(
      "boot",
      catatan
    );
  }
}

// ==================================================
// 12. TAMPILKAN RIWAYAT
// ==================================================

void tampilkanRiwayat() {

  int jumlah =
    prefs.getInt("logCount", 0);

  int indeksBerikutnya =
    prefs.getInt("logNext", 0);

  Serial.println();
  Serial.println("========== RIWAYAT GASGUARD ==========");

  if (jumlah == 0) {

    Serial.println(
      "Belum ada kejadian tercatat."
    );

  } else {

    int awal = (jumlah < JUMLAH_LOG)
                 ? 0
                 : indeksBerikutnya;

    for (int i = 0; i < jumlah; i++) {

      int indeks =
        (awal + i) % JUMLAH_LOG;

      String kunci =
        "log" + String(indeks);

      Serial.println(
        prefs.getString(
          kunci.c_str(),
          "Catatan kosong"
        )
      );
    }
  }

  Serial.println("======================================");
  Serial.println();
}

// ==================================================
// 13. PENDAFTARAN PENGGUNA TELEGRAM
// ==================================================

bool chatTerdaftar(const String& chatId) {

  for (int i = 0; i < jumlahPenerima; i++) {

    if (daftarChat[i] == chatId) {
      return true;
    }
  }

  return false;
}

bool daftarkanChat(const String& chatId) {

  if (chatId.length() == 0) {
    return false;
  }

  if (chatTerdaftar(chatId)) {
    return true;
  }

  if (jumlahPenerima >= MAX_PENERIMA) {

    Serial.println(
      "Daftar penerima penuh!"
    );

    return false;
  }

  daftarChat[jumlahPenerima] = chatId;
  jumlahPenerima++;

  String data = "";

  for (int i = 0; i < jumlahPenerima; i++) {

    if (i > 0) {
      data += ",";
    }

    data += daftarChat[i];
  }

  prefs.putString(
    "recipients",
    data
  );

  Serial.print("Penerima terdaftar: ");
  Serial.println(chatId);

  return true;
}

// ==================================================
// 14. MEMUAT DAFTAR TELEGRAM
// ==================================================

void muatDaftarChat() {

  String data =
    prefs.getString("recipients", "");

  jumlahPenerima = 0;

  int mulai = 0;

  while (
    mulai < data.length() &&
    jumlahPenerima < MAX_PENERIMA
  ) {

    int akhir =
      data.indexOf(',', mulai);

    if (akhir == -1) {
      akhir = data.length();
    }

    String id =
      data.substring(mulai, akhir);

    id.trim();

    if (
      id.length() > 0 &&
      !chatTerdaftar(id)
    ) {

      daftarChat[jumlahPenerima++] = id;
    }

    mulai = akhir + 1;
  }

  Serial.print(
    "Jumlah penerima tersimpan: "
  );

  Serial.println(jumlahPenerima);
}

// ==================================================
// 15. ENCODE TELEGRAM
// ==================================================

String urlEncode(const String& teks) {

  String hasil;
  char hex[4];

  for (
    size_t i = 0;
    i < teks.length();
    i++
  ) {

    uint8_t c = (uint8_t)teks[i];

    if (
      (c >= 'A' && c <= 'Z') ||
      (c >= 'a' && c <= 'z') ||
      (c >= '0' && c <= '9') ||
      c == '-' ||
      c == '_' ||
      c == '.' ||
      c == '~'
    ) {

      hasil += (char)c;

    } else {

      sprintf(hex, "%%%02X", c);
      hasil += hex;
    }
  }

  return hasil;
}

// ==================================================
// 16. KIRIM TELEGRAM
// ==================================================

bool kirimTelegramKe(
  const String& chatId,
  const String& pesan
) {

  if (WiFi.status() != WL_CONNECTED) {

    Serial.println(
      "Telegram gagal: WiFi offline"
    );

    return false;
  }

  WiFiClientSecure client;

  // Khusus prototipe
  client.setInsecure();

  HTTPClient http;
  http.setTimeout(8000);

  String url =
    "https://api.telegram.org/bot";

  url += BOT_TOKEN;
  url += "/sendMessage";

  if (!http.begin(client, url)) {

    Serial.println(
      "Telegram gagal koneksi"
    );

    return false;
  }

  http.addHeader(
    "Content-Type",
    "application/x-www-form-urlencoded"
  );

  String data = "chat_id=";

  data += urlEncode(chatId);
  data += "&text=";
  data += urlEncode(pesan);

  int kode = http.POST(data);

  Serial.print("Telegram HTTP: ");
  Serial.println(kode);

  String respons = http.getString();

  if (kode != 200) {
    Serial.println(respons);
  }

  http.end();

  return kode == 200;
}

// ==================================================
// 17. KIRIM KE SEMUA PENGGUNA
// ==================================================

bool kirimTelegramSemua(
  const String& pesan
) {

  if (jumlahPenerima == 0) {

    Serial.println(
      "Belum ada pengguna /start"
    );

    return false;
  }

  bool semuaBerhasil = true;

  for (
    int i = 0;
    i < jumlahPenerima;
    i++
  ) {

    bool sukses = kirimTelegramKe(
      daftarChat[i],
      pesan
    );

    if (!sukses) {
      semuaBerhasil = false;
    }

    delay(150);
  }

  return semuaBerhasil;
}

// ==================================================
// 18. CEK PENDAFTARAN TELEGRAM
// ==================================================

void cekPendaftaranTelegram() {

  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.setTimeout(8000);

  String url =
    "https://api.telegram.org/bot";

  url += BOT_TOKEN;
  url += "/getUpdates?offset=";
  url += String(lastUpdateId);
  url += "&timeout=0";

  if (!http.begin(client, url)) {
    return;
  }

  int kode = http.GET();

  if (kode != 200) {

    Serial.print(
      "getUpdates HTTP: "
    );

    Serial.println(kode);

    http.end();
    return;
  }

  DynamicJsonDocument doc(12288);

  DeserializationError error =
    deserializeJson(
      doc,
      http.getStream()
    );

  http.end();

  if (error) {

    Serial.println(
      "Gagal membaca JSON Telegram"
    );

    return;
  }

  if (!(doc["ok"] | false)) {
    return;
  }

  JsonArray hasil =
    doc["result"].as<JsonArray>();

  for (JsonObject update : hasil) {

    long updateId =
      update["update_id"] | 0L;

    if (updateId >= lastUpdateId) {
      lastUpdateId = updateId + 1;
    }

    JsonObject pesan =
      update["message"];

    if (pesan.isNull()) {
      continue;
    }

    String teks =
      pesan["text"] | "";

    if (
      !teks.startsWith("/start") &&
      !teks.startsWith("/daftar")
    ) {
      continue;
    }

    String jenisChat =
      pesan["chat"]["type"] | "";

    if (jenisChat != "private") {
      continue;
    }

    String chatId = String(
      pesan["chat"]["id"].as<long long>()
    );

    bool sudahAda =
      chatTerdaftar(chatId);

    if (daftarkanChat(chatId)) {

      String balasan;

      if (sudahAda) {

        balasan =
          "GASGUARD IoT MINI\n"
          "Akun Anda sudah terdaftar.";

      } else {

        balasan =
          "GASGUARD IoT MINI\n"
          "Pendaftaran berhasil!\n"
          "Anda akan menerima "
          "notifikasi kebocoran gas.";
      }

      kirimTelegramKe(
        chatId,
        balasan
      );

      if (!sudahAda) {

        catatKejadian(
          "PENGGUNA TELEGRAM BARU TERDAFTAR"
        );
      }

    } else {

      kirimTelegramKe(
        chatId,
        "Pendaftaran gagal. "
        "Kapasitas pengguna penuh."
      );
    }
  }
}

// ==================================================
// 19. SENSOR MQ-5 + BUZZER + BLYNK
// ==================================================

void cekSensor() {

  unsigned long sekarang = millis();

  int nilaiDO =
    digitalRead(MQ5_PIN);

  bool gas =
    (nilaiDO == GAS_DETECTED);

  if (gas) {

    mulaiNormal = 0;

    if (mulaiBahaya == 0) {
      mulaiBahaya = sekarang;
    }

    if (
      sekarang - mulaiBahaya >=
      DETEKSI_MS
    ) {
      alarmSensor = true;
    }

  } else {

    mulaiBahaya = 0;

    if (mulaiNormal == 0) {
      mulaiNormal = sekarang;
    }

    if (
      sekarang - mulaiNormal >=
      NORMAL_MS
    ) {
      alarmSensor = false;
    }
  }

  bool kondisiBahaya =
    alarmSensor || simulasi;

  digitalWrite(
    BUZZER_PIN,
    kondisiBahaya ? HIGH : LOW
  );

  if (kondisiBahaya != alarmAktif) {

    alarmAktif = kondisiBahaya;

    if (alarmAktif) {

      blynkTerkirim = false;
      telegramTerkirim = false;
      whatsappTerkirim = false;

      waktuTelegram = 0;
      terakhirCobaWA = 0;

      catatKejadian(
        simulasi
          ? "SIMULASI ALARM AKTIF"
          : "ALARM BAHAYA AKTIF"
      );

      Serial.println(
        "ALARM GASGUARD AKTIF!"
      );

    } else {

      catatKejadian(
        "KONDISI KEMBALI NORMAL"
      );

      Serial.println(
        "ALARM GASGUARD NORMAL"
      );
    }
  }

  Serial.print("MQ5 DO: ");
  Serial.print(nilaiDO);

  Serial.print(" | Status: ");

  Serial.println(
    alarmAktif
      ? "BAHAYA"
      : "NORMAL"
  );

  // ========== BLYNK ==========

  if (Blynk.connected()) {

    Blynk.virtualWrite(
      V0,
      alarmAktif ? 1 : 0
    );

    Blynk.virtualWrite(
      V1,
      alarmAktif ? 1 : 0
    );

    if (
      alarmAktif &&
      !blynkTerkirim
    ) {

      Blynk.logEvent(
        "kebocoran_gas",
        "BAHAYA! Potensi kebocoran LPG!"
      );

      blynkTerkirim = true;

      Serial.println(
        "Event Blynk dikirim"
      );
    }
  }
}

// ==================================================
// 20. NOTIFIKASI TELEGRAM OTOMATIS
// ==================================================

void cekTelegram() {

  if (
    !alarmAktif ||
    telegramTerkirim
  ) {
    return;
  }

  if (
    waktuTelegram != 0 &&
    millis() - waktuTelegram <
    RETRY_TELEGRAM
  ) {
    return;
  }

  waktuTelegram = millis();

  String pesan =
    "GASGUARD IoT MINI\n"
    "PERINGATAN!\n"
    "Potensi kebocoran gas LPG terdeteksi.\n"
    "Status: BAHAYA\n"
    "Hindari sumber api dan sakelar listrik.\n"
    "Jauhi lokasi yang dicurigai bocor.";

  if (kirimTelegramSemua(pesan)) {

    telegramTerkirim = true;

    catatKejadian(
      "NOTIFIKASI TELEGRAM TERKIRIM KE SEMUA PENERIMA"
    );

    Serial.println(
      "Notifikasi Telegram berhasil"
    );

  } else {

    catatKejadian(
      "PENGIRIMAN NOTIFIKASI TELEGRAM GAGAL/SEBAGIAN"
    );

    Serial.println(
      "Notifikasi Telegram akan dicoba ulang"
    );
  }
}

// ==================================================
// 21. CEK KONEKSI WIFI & BLYNK
// ==================================================

void cekKoneksi() {

  bool wifiSekarang =
    (WiFi.status() == WL_CONNECTED);

  if (
    wifiSekarang != wifiSebelumnya
  ) {

    wifiSebelumnya = wifiSekarang;

    catatKejadian(
      wifiSekarang
        ? "WI-FI TERSAMBUNG"
        : "WI-FI TERPUTUS"
    );
  }

  if (!wifiSekarang) {

    WiFi.reconnect();
    return;
  }

  if (!Blynk.connected()) {
    Blynk.connect(500);
  }
}

// ==================================================
// 22. SETUP
// ==================================================

void setup() {

  Serial.begin(115200);

  pinMode(
    MQ5_PIN,
    INPUT
  );

  pinMode(
    BUZZER_PIN,
    OUTPUT
  );

  digitalWrite(
    BUZZER_PIN,
    LOW
  );

  prefs.begin(
    "gasguard",
    false
  );

  muatDaftarChat();

  catatKejadian(
    "PERANGKAT DINYALAKAN / SISTEM MULAI"
  );

  WiFi.mode(WIFI_STA);

  WiFi.begin(
    ssid,
    pass
  );

  configTzTime(
    "WIB-7",
    "pool.ntp.org",
    "time.google.com"
  );

  Blynk.config(
    BLYNK_AUTH_TOKEN
  );

  // Sensor selalu dicek berkala
  timer.setInterval(
    500L,
    cekSensor
  );

  // Telegram
  timer.setInterval(
    1000L,
    cekTelegram
  );

  timer.setInterval(
    5000L,
    cekPendaftaranTelegram
  );

  // WiFi dan Blynk
  timer.setInterval(
    10000L,
    cekKoneksi
  );

  // Website Analytics
  timer.setInterval(
    1000L,
    prosesAntreanWeb
  );

  // WhatsApp
  timer.setInterval(
    2000L,
    cekWhatsApp
  );

  Serial.println();
  Serial.println("==================================");
  Serial.println("GASGUARD IoT MINI");
  Serial.println("SMART GAS HISTORY ANALYTICS");
  Serial.println("==================================");
  Serial.println("MQ-5         : AKTIF");
  Serial.println("BUZZER       : AKTIF");
  Serial.println("BLYNK        : DIKONFIGURASI");
  Serial.println("TELEGRAM     : DIKONFIGURASI");
  Serial.println("WEB HISTORY  : DIKONFIGURASI");
  Serial.println("WHATSAPP     : DIKONFIGURASI");
  Serial.println("==================================");

  Serial.println("T = Simulasi alarm ON/OFF");
  Serial.println("H = Lihat riwayat");
  Serial.println("L = Lihat pengguna Telegram");
}

// ==================================================
// 23. LOOP
// ==================================================

void loop() {

  if (Serial.available()) {

    char perintah =
      Serial.read();

    // SIMULASI ALARM
    if (
      perintah == 'T' ||
      perintah == 't'
    ) {

      simulasi = !simulasi;

      Serial.println(
        simulasi
          ? "SIMULASI ON"
          : "SIMULASI OFF"
      );
    }

    // LIHAT RIWAYAT
    if (
      perintah == 'H' ||
      perintah == 'h'
    ) {

      tampilkanRiwayat();
    }

    // LIHAT PENGGUNA TELEGRAM
    if (
      perintah == 'L' ||
      perintah == 'l'
    ) {

      Serial.print(
        "Jumlah penerima: "
      );

      Serial.println(
        jumlahPenerima
      );

      for (
        int i = 0;
        i < jumlahPenerima;
        i++
      ) {

        Serial.println(
          daftarChat[i]
        );
      }
    }
  }

  if (Blynk.connected()) {
    Blynk.run();
  }

  timer.run();
}
