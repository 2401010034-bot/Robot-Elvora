#include <Arduino.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <Adafruit_MLX90614.h>
#include <RTClib.h>
#include <ESP32Servo.h>
#include <SPI.h>
#include <SD.h>

// ================= KONFIGURASI MQTT & FIREBASE =================
const char* mqtt_server = "broker.hivemq.com";
String namaMobil = "mobil_elvora";

// URL Firebase Realtime Database (akhiri dengan .json)
const char* firebaseUrl = "https://garudaoperationiot-default-rtdb.asia-southeast1.firebasedatabase.app/missions/team18.json";

// WiFi milik ESP32 sendiri (Access Point). Password minimal 8 karakter. GANTI sesuai keinginan.
const char* AP_PASSWORD = "elvora1234";
String apSSID = "mobil_elvora_AP";

WiFiClient espClient;
PubSubClient client(espClient);
WiFiManager wm;

// ================= KONFIGURASI PIN ESP32 =================
// Motor Kiri (L298N)
const int ENA = 33;
const int IN1 = 25;
const int IN2 = 26;

// Motor Kanan (L298N)
const int ENB = 13;
const int IN3 = 27;
const int IN4 = 14;

// Servo Lengan & Capit
const int PIN_SERVO_LENGAN = 17;
const int PIN_SERVO_CAPIT = 16;

// MicroSD Card (SPI CS) & Tombol BOOT
const int SD_CS = 5;
const int PIN_BOOT = 0;

// ================= OBJEK SENSOR & AKTUATOR =================
Adafruit_MLX90614 mlx = Adafruit_MLX90614();
bool sensorTersedia = false;

RTC_DS3231 rtc;
Servo servoLengan;
Servo servoCapit;

bool sdTersedia = false;
unsigned long lastTimerTelemetri = 0;

// Variabel kecepatan & arah aktif
int kecepatanMotor = 200;
String arahSekarang = "STOP";

// Variabel bersama antar-Core
volatile float suhuTerkini = 0.0;
volatile bool statusFirebaseOK = false;
volatile bool firebaseDitolak = false;
volatile bool updateStatusFirebase = false;
char jamTerkini[12] = "00:00:00";
String statusSDTerkini = "Tidak Ada";

// ================= FUNGSI KONTROL MOTOR =================
void berhenti() {
  arahSekarang = "STOP";
  digitalWrite(IN1, LOW); digitalWrite(IN2, LOW);
  digitalWrite(IN3, LOW); digitalWrite(IN4, LOW);
  analogWrite(ENA, 0);
  analogWrite(ENB, 0);
}

void maju() {
  arahSekarang = "MAJU";
  digitalWrite(IN1, HIGH); digitalWrite(IN2, LOW);
  digitalWrite(IN3, HIGH); digitalWrite(IN4, LOW);
  analogWrite(ENA, kecepatanMotor);
  analogWrite(ENB, kecepatanMotor);
}

void mundur() {
  arahSekarang = "MUNDUR";
  digitalWrite(IN1, LOW); digitalWrite(IN2, HIGH);
  digitalWrite(IN3, LOW); digitalWrite(IN4, HIGH);
  analogWrite(ENA, kecepatanMotor);
  analogWrite(ENB, kecepatanMotor);
}

void belokKiri() {
  arahSekarang = "KIRI";
  digitalWrite(IN1, LOW); digitalWrite(IN2, HIGH);
  digitalWrite(IN3, HIGH); digitalWrite(IN4, LOW);
  analogWrite(ENA, kecepatanMotor);
  analogWrite(ENB, kecepatanMotor);
}

void belokKanan() {
  arahSekarang = "KANAN";
  digitalWrite(IN1, HIGH); digitalWrite(IN2, LOW);
  digitalWrite(IN3, LOW); digitalWrite(IN4, HIGH);
  analogWrite(ENA, kecepatanMotor);
  analogWrite(ENB, kecepatanMotor);
}

// ================= LOGIKA SERIAL & MQTT LOG =================
void kirimLog(String pesan) {
  Serial.println(pesan);
  if (client.connected()) {
    client.publish((namaMobil + "/serial").c_str(), pesan.c_str());
  }
}

// ================= CALLBACK PESAN MQTT MASUK =================
void callback(char* topic, byte* payload, unsigned int length) {
  String topikStr = String(topic);
  String pesan = "";

  for (unsigned int i = 0; i < length; i++) {
    pesan += (char)payload[i];
  }

  pesan.trim();

  if (topikStr == (namaMobil + "/arah")) {
    if (pesan == "MAJU") maju();
    else if (pesan == "MUNDUR") mundur();
    else if (pesan == "KIRI") belokKiri();
    else if (pesan == "KANAN") belokKanan();
    else berhenti();
  }
  else if (topikStr == (namaMobil + "/kecepatan")) {
    kecepatanMotor = constrain(pesan.toInt(), 100, 255);
    if (arahSekarang != "STOP") {
      analogWrite(ENA, kecepatanMotor);
      analogWrite(ENB, kecepatanMotor);
    }
  }
  else if (topikStr == (namaMobil + "/lengan")) {
    int sudut = constrain(pesan.toInt(), 0, 180);
    servoLengan.write(sudut);
  }
  else if (topikStr == (namaMobil + "/capit")) {
    int sudut = constrain(pesan.toInt(), 0, 180);
    servoCapit.write(sudut);
  }
  else if (topikStr == (namaMobil + "/wifi") && pesan == "RESET") {
    kirimLog("Perintah Reset WiFi diterima. Membuka WiFiManager...");
    delay(500);
    wm.resetSettings();
    ESP.restart();
  }
}

// ================= KONEKSI ULANG MQTT =================
void reconnectMQTT() {
  static unsigned long lastCoba = 0;
  if (client.connected()) return;
  if (millis() - lastCoba < 5000) return;   // jeda 5 detik antar percobaan
  lastCoba = millis();

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[MQTT] WiFi STA belum terhubung");
    return;
  }

  String clientId = "ESP32_" + namaMobil + "_" + String(random(0xffff), HEX);
  Serial.print("[MQTT] Menyambung ke broker... ");

  if (client.connect(clientId.c_str())) {
    Serial.println("OK");
    client.subscribe((namaMobil + "/arah").c_str());
    client.subscribe((namaMobil + "/kecepatan").c_str());
    client.subscribe((namaMobil + "/lengan").c_str());
    client.subscribe((namaMobil + "/capit").c_str());
    client.subscribe((namaMobil + "/wifi").c_str());

    client.publish((namaMobil + "/ssid").c_str(), WiFi.SSID().c_str(), true);

    servoLengan.write(15);
    servoCapit.write(15);
    client.publish((namaMobil + "/lengan").c_str(), "15");
    client.publish((namaMobil + "/capit").c_str(), "15");

    kirimLog("MQTT Terhubung (" + namaMobil + ") - Servo 15 deg");
  } else {
    Serial.printf("GAGAL, state=%d\n", client.state());
  }
}

// ================= TASK LATAR BELAKANG DI CORE 0 =================
void taskBackground(void *pvParameters) {
  unsigned long lastSuhu = 0;
  unsigned long lastSD = 0;
  unsigned long lastFirebase = 0;

  for (;;) {

    // 1. Baca MLX90614 setiap 1 detik
    if (millis() - lastSuhu >= 1000) {
      lastSuhu = millis();

      if (sensorTersedia) {
        float bacaSuhu = mlx.readObjectTempC();

        if (!isnan(bacaSuhu) && bacaSuhu > -70 && bacaSuhu < 380) {
          suhuTerkini = bacaSuhu;
        }
      }
    }

    DateTime now = rtc.now();
    snprintf(jamTerkini, sizeof(jamTerkini), "%02d:%02d:%02d",
             now.hour(), now.minute(), now.second());

    // 2. Simpan rekaman ke SD Card setiap 3 detik
    if (millis() - lastSD >= 3000) {
      lastSD = millis();

      if (sdTersedia) {
        File file = SD.open("/log_robot.csv", FILE_APPEND);

        if (file) {
          file.println(String(jamTerkini) + "," + String(suhuTerkini, 2));
          file.close();
          statusSDTerkini = "Tersimpan";
        } else {
          statusSDTerkini = "Gagal Tulis";
        }
      }
    }

    // 3. Kirim ke Firebase ketika suhu >= 45°C (hotspot terdeteksi).
    // Kalau tim belum dijadikan aktif di dashboard, Rules Firebase menolak (401/403).
    if (suhuTerkini >= 45.0 && (millis() - lastFirebase >= 2500)) {
      lastFirebase = millis();

      if (WiFi.status() == WL_CONNECTED) {
        bool berhasil = false;
        firebaseDitolak = false;

        WiFiClientSecure secure;
        secure.setInsecure();            // lewati verifikasi sertifikat (cukup untuk lomba)
        secure.setTimeout(5);            // detik

        HTTPClient http;
        http.setReuse(false);
        http.setConnectTimeout(5000);
        http.setTimeout(5000);

        if (http.begin(secure, firebaseUrl)) {
          http.addHeader("Content-Type", "application/json");

          String jsonPayload = "{\"temperature\":" + String(suhuTerkini, 2) + ",\"hotspot\":true}";
          int httpResponseCode = http.PATCH(jsonPayload);

          if (httpResponseCode > 0 && httpResponseCode < 300) {
            berhasil = true;
          } else if (httpResponseCode == 401 || httpResponseCode == 403) {
            firebaseDitolak = true;
            Serial.println("[FIREBASE] ACCESS DENIED - tim belum diaktifkan. Klik 'Jadikan aktif' di dashboard.");
          } else {
            Serial.printf("[FIREBASE] Gagal, kode: %d (%s)\n", httpResponseCode,
                          httpResponseCode < 0 ? HTTPClient::errorToString(httpResponseCode).c_str()
                                               : http.getString().c_str());
          }
          http.end();
        } else {
          Serial.println("[FIREBASE] http.begin gagal");
        }

        statusFirebaseOK = berhasil;
        updateStatusFirebase = true;
      } else {
        Serial.println("[FIREBASE] WiFi tidak terhubung");
      }
    }

    vTaskDelay(300 / portTICK_PERIOD_MS);
  }
}

// Nyalakan AP ESP32 sambil tetap terhubung ke WiFi internet (mode AP + STA).
void aktifkanAP() {
  if (WiFi.getMode() != WIFI_AP_STA) WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apSSID.c_str(), AP_PASSWORD);
}

// ================= SETUP =================
void setup() {
  Serial.begin(115200);
  pinMode(PIN_BOOT, INPUT_PULLUP);

  // Pasang timer khusus servo PALING AWAL sebelum analogWrite motor dipakai
  ESP32PWM::allocateTimer(2);
  ESP32PWM::allocateTimer(3);
  servoLengan.setPeriodHertz(50);
  servoCapit.setPeriodHertz(50);
  servoLengan.attach(PIN_SERVO_LENGAN, 500, 2400);
  servoCapit.attach(PIN_SERVO_CAPIT, 500, 2400);
  servoLengan.write(15);
  servoCapit.write(15);

  Wire.begin(21, 22);

  // Setup Pin Motor setelah servo terpasang
  pinMode(ENA, OUTPUT); pinMode(IN1, OUTPUT); pinMode(IN2, OUTPUT);
  pinMode(ENB, OUTPUT); pinMode(IN3, OUTPUT); pinMode(IN4, OUTPUT);
  berhenti();

  // Setup Sensor Suhu MLX90614
  if (mlx.begin()) {
    sensorTersedia = true;
    Serial.println("Sensor MLX90614 berhasil terdeteksi.");
  } else {
    sensorTersedia = false;
    Serial.println("[PERINGATAN] Sensor MLX90614 tidak terdeteksi!");
  }

  // Setup RTC DS3231
  if (!rtc.begin()) {
    Serial.println("[PERINGATAN] RTC DS3231 tidak terdeteksi di SDA(21)/SCL(22)!");
  } else if (rtc.lostPower()) {
    Serial.println("[INFO] RTC kehilangan daya, menyetel jam sesuai waktu compile...");
    rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
  }

  // Setup SD Card
  if (SD.begin(SD_CS)) {
    sdTersedia = true;
    Serial.println("SD Card siap.");
  } else {
    sdTersedia = false;
    Serial.println("SD Card gagal / tidak terpasang.");
  }

  // Koneksi WiFi dengan batas waktu 5 detik sebelum masuk WiFiManager
  WiFi.mode(WIFI_STA);

  if (digitalRead(PIN_BOOT) == LOW) {
    Serial.println("[NOTIF] Tombol BOOT ditekan -> Mereset WiFi...");
    wm.resetSettings();
  }

  WiFi.begin();
  Serial.print("Menyambung ke WiFi tersimpan (maks 5 detik)");

  unsigned long mulaiKoneksi = millis();

  while (WiFi.status() != WL_CONNECTED && (millis() - mulaiKoneksi < 5000)) {
    delay(250);
    Serial.print(".");
  }

  if (WiFi.status() != WL_CONNECTED) {
    String portalAP = namaMobil + "_Setup";

    Serial.println("\n[NOTIF] WiFi tidak menyambung dalam 5 detik!");
    Serial.println("[NOTIF] Membuka WiFiManager -> Sambungkan HP ke WiFi: " + portalAP);

    if (!wm.startConfigPortal(portalAP.c_str(), AP_PASSWORD)) {
      Serial.println("Gagal mengatur WiFi baru, merestart...");
      delay(1000);
      ESP.restart();
    }
  }

  Serial.println("\nWiFi Terhubung! IP: " + WiFi.localIP().toString());
  WiFi.setSleep(false);

  // WiFiManager mematikan AP setelah selesai; nyalakan lagi agar WiFi ESP tidak hilang.
  WiFi.setAutoReconnect(true);
  aktifkanAP();
  Serial.println("AP ESP32 aktif: " + apSSID + " | IP AP: " + WiFi.softAPIP().toString());

  espClient.setNoDelay(true);
  client.setServer(mqtt_server, 1883);
  client.setCallback(callback);

  // Jalankan Task Sensor, SD Card & Firebase di Core 0 (stack 16384 untuk TLS)
  xTaskCreatePinnedToCore(
    taskBackground,
    "TaskBackground",
    16384,
    NULL,
    1,
    NULL,
    0
  );
}

// ================= LOOP UTAMA DI CORE 1 =================
void loop() {
  if (!client.connected()) {
    reconnectMQTT();
  }

  client.loop();

  unsigned long sekarang = millis();

  // Pastikan AP ESP32 tidak hilang (cek tiap 5 detik).
  static unsigned long lastCekAP = 0;
  if (sekarang - lastCekAP >= 5000) {
    lastCekAP = sekarang;
    if (WiFi.getMode() != WIFI_AP_STA) aktifkanAP();
  }

  // Laporkan status pengiriman suhu >= 45°C ke dashboard MQTT
  if (updateStatusFirebase) {
    updateStatusFirebase = false;

    if (client.connected()) {
      client.publish((namaMobil + "/firebase").c_str(),
                     statusFirebaseOK ? "Terkirim (>=45C)"
                                      : (firebaseDitolak ? "Access Denied (tim belum aktif)" : "Gagal"));
    }
  }

  // Kirim Telemetri MQTT setiap 1 detik
  if (sekarang - lastTimerTelemetri >= 1000) {
    lastTimerTelemetri = sekarang;

    if (client.connected()) {
      client.publish((namaMobil + "/suhu").c_str(), String(suhuTerkini, 2).c_str());
      client.publish((namaMobil + "/waktu").c_str(), jamTerkini);
      client.publish((namaMobil + "/sd").c_str(), statusSDTerkini.c_str());
    }
  }
}