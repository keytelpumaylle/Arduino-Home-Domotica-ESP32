#include <WiFi.h>
#include <HTTPClient.h>
#include <SPI.h>
#include <MFRC522.h>
#include <time.h>
#include <ArduinoJson.h>

// Pines RFID
#define SS_PIN      5
#define RST_PIN     22

// Pines para los LEDs (representan las luces de la casa)
#define LED1 13  // GPIO13 (D13) - Sala
#define LED2 12  // GPIO12 (D12) - Dormitorio  
#define LED3 14  // GPIO14 (D14) - Cocina

// Pin del buzzer (opcional)
#define BUZZER_PIN 4

MFRC522 rfid(SS_PIN, RST_PIN);

// 🔐 Credenciales WiFi
const char* ssid     = "nombre de la red wifi";
const char* password = "contraseña del wifi";

// 🌍 Zona horaria de Lima, Perú (GMT-5)
const char* ntpServer        = "pool.ntp.org";
const long  gmtOffset_sec    = -5 * 3600;
const int   daylightOffset_sec = 0;

// 🌐 URLs del API
const char* apiUrl = "http://192.168.18.93:3000/rfid";
const char* ledApiUrl = "http://192.168.18.93:3001/led";

// Variables de estado de los LEDs
bool led1State = false;
bool led2State = false;
bool led3State = false;

// Variables para sincronización automática
unsigned long lastLedSync = 0;
const unsigned long LED_SYNC_INTERVAL = 5000; // Consultar cada 5 segundos

// Tiempo de espera para apagar LEDs automáticamente (opcional)
unsigned long ledTimeout = 60000; // 60 segundos
unsigned long lastCardRead = 0;

void setup() {
  Serial.begin(115200);
  
  // Configurar pines de LEDs como salidas
  pinMode(LED1, OUTPUT);
  pinMode(LED2, OUTPUT);
  pinMode(LED3, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  
  // Asegurar que todo esté apagado al inicio
  digitalWrite(LED1, LOW);
  digitalWrite(LED2, LOW);
  digitalWrite(LED3, LOW);
  digitalWrite(BUZZER_PIN, LOW);

  // Conexión a WiFi
  WiFi.begin(ssid, password);
  Serial.print("Conectando a WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\n✅ Conectado a WiFi");
  Serial.print("IP: ");
  Serial.println(WiFi.localIP());

  // Configurar hora NTP
  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);

  // Inicializar módulo RFID
  SPI.begin();
  rfid.PCD_Init();
  Serial.println("📡 Sistema listo. Acerque una tarjeta...");
  Serial.println("🏠 Control de luces de la casa activado");
  
  // Sincronización inicial de LEDs
  sincronizarEstadoLEDs();
}

void loop() {
  // Sincronización automática de LEDs cada cierto intervalo
  if (millis() - lastLedSync > LED_SYNC_INTERVAL) {
    sincronizarEstadoLEDs();
    lastLedSync = millis();
  }

  // Verificar timeout de LEDs (opcional - apagar después de cierto tiempo)
  if (lastCardRead > 0 && (millis() - lastCardRead > ledTimeout)) {
    apagarTodosLosLEDs();
    lastCardRead = 0;
    Serial.println("⏰ Timeout - Apagando todas las luces");
  }

  // Espera a que haya una nueva tarjeta
  if (rfid.PICC_IsNewCardPresent() && rfid.PICC_ReadCardSerial()) {
    // Leer UID
    String label_id = "";
    for (byte i = 0; i < rfid.uid.size; i++) {
      if (rfid.uid.uidByte[i] < 0x10) label_id += "0";
      label_id += String(rfid.uid.uidByte[i], HEX);
    }
    label_id.toUpperCase();

    if (label_id.length() > 0) {
      Serial.println("\n🔖 Tarjeta detectada: " + label_id);
      
      // Feedback visual/sonoro de lectura
      buzzerBeep(100);
      
      // Obtener hora local
      struct tm timeinfo;
      if (getLocalTime(&timeinfo)) {
        // Convertir a epoch ms
        time_t nowSec = mktime(&timeinfo);
        unsigned long nowMs = (unsigned long)nowSec * 1000UL;

        // Construir JSON simplificado
        StaticJsonDocument<512> doc;
        doc["uuidCard"] = label_id;
        
        String jsonBody;
        serializeJson(doc, jsonBody);

        // Mostrar JSON en consola
        Serial.println("📤 Enviando al servidor:");
        Serial.println(jsonBody);

        String apiGet = apiUrl + String('/') + String(label_id);

        // Enviar GET al API y procesar respuesta
        if (WiFi.status() == WL_CONNECTED) {
          HTTPClient http;
          http.begin(apiUrl);
          http.addHeader("Content-Type", "application/json");
          
          int httpResponseCode = http.GET();
          
          if (httpResponseCode == 200) {
            String response = http.getString();
            Serial.println("✅ Api del servidor:");
            Serial.println(apiGet);
            Serial.println("✅ Respuesta del servidor:");
            Serial.println(response);
            
            // Variables para el procesamiento
            String cardId = label_id;
            cardId.toUpperCase();
            bool tarjetaEncontrada = false;
            
            // Parsear el JSON
            DynamicJsonDocument doc(2048);
            DeserializationError error = deserializeJson(doc, response);
            
            if (error) {
                Serial.print("❌ Error parseando JSON: ");
                Serial.println(error.c_str());
            } else {
                // Recorrer todos los elementos del array JSON
                for (JsonObject obj : doc.as<JsonArray>()) {
                    const char* uuidCard = obj["uuidCard"];
                    String uuidUpper = String(uuidCard);
                    uuidUpper.toUpperCase();
                    
                    // Comparar con la tarjeta actual
                    if (uuidUpper == cardId) {
                        tarjetaEncontrada = true;
                        Serial.println("🟢 Tarjeta encontrada en el sistema");
                        
                        // Sincronizar inmediatamente después de lectura exitosa
                        sincronizarEstadoLEDs();
                        break;
                    }
                }
                
                if (!tarjetaEncontrada) {
                    Serial.println("🔴 Tarjeta NO registrada");
                    accesoDenegado();
                }
            }
            
          } else {
            Serial.print("❌ Error HTTP: ");
            Serial.println(httpResponseCode);
            errorConexion();
          }
          
          http.end();
        } else {
          Serial.println("❌ No conectado a WiFi");
          errorConexion();
        }
      } else {
        Serial.println("❌ No se pudo obtener la hora.");
      }
    }

    // Halt PICC
    rfid.PICC_HaltA();
    // Stop encryption on PCD
    rfid.PCD_StopCrypto1();
    
    // Anti-rebote
    delay(1500);
  }
}

// 🔄 Función para sincronizar el estado de los LEDs con la base de datos
void sincronizarEstadoLEDs() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("❌ No conectado a WiFi - no se puede sincronizar");
    return;
  }

  HTTPClient http;
  http.begin(ledApiUrl);
  http.addHeader("accept", "*/*");
  
  int httpResponseCode = http.GET();
  
  if (httpResponseCode == 200) {
    String response = http.getString();
    Serial.println("🔄 Sincronizando estado de LEDs...");
    //Serial.println("Respuesta API LEDs: " + response);
    
    // Parsear respuesta JSON
    DynamicJsonDocument doc(2048);
    DeserializationError error = deserializeJson(doc, response);
    
    if (error) {
      Serial.print("❌ Error parseando JSON de LEDs: ");
      Serial.println(error.c_str());
      http.end();
      return;
    }
    
    // Procesar cada LED en la respuesta
    for (JsonObject led : doc.as<JsonArray>()) {
      int idLed = led["idLed"];
      String nombreSala = led["nombreSala"];
      String estado = led["estado"];
      
      bool nuevoEstado = (estado == "on");
      
      // Actualizar LEDs según su ID
      switch (idLed) {
        case 1: // Sala
          if (led1State != nuevoEstado) {
            led1State = nuevoEstado;
            digitalWrite(LED1, nuevoEstado ? HIGH : LOW);
            Serial.println("💡 " + nombreSala + " - " + (nuevoEstado ? "ENCENDIDO" : "APAGADO"));
          }
          break;
          
        case 2: // Cosina/Dormitorio
          if (led2State != nuevoEstado) {
            led2State = nuevoEstado;
            digitalWrite(LED2, nuevoEstado ? HIGH : LOW);
            Serial.println("💡 " + nombreSala + " - " + (nuevoEstado ? "ENCENDIDO" : "APAGADO"));
          }
          break;
          
        case 3: // Dormitorio/Cocina
          if (led3State != nuevoEstado) {
            led3State = nuevoEstado;
            digitalWrite(LED3, nuevoEstado ? HIGH : LOW);
            Serial.println("💡 " + nombreSala + " - " + (nuevoEstado ? "ENCENDIDO" : "APAGADO"));
          }
          break;
          
        default:
          Serial.println("⚠️ ID de LED no reconocido: " + String(idLed));
          break;
      }
    }
    
  } else {
    Serial.print("❌ Error HTTP al sincronizar LEDs: ");
    Serial.println(httpResponseCode);
  }
  
  http.end();
}

// Procesar la respuesta JSON del servidor (función original mantenida)
void procesarRespuestaServidor(String jsonResponse) {
  StaticJsonDocument<1024> doc;
  DeserializationError error = deserializeJson(doc, jsonResponse);
  
  if (error) {
    Serial.print("❌ Error parseando JSON: ");
    Serial.println(error.c_str());
    return;
  }
  
  // Verificar si el usuario está autorizado
  bool authorized = doc["authorized"] | false;
  
  if (authorized) {
    Serial.println("✅ Usuario autorizado");
    
    // Obtener nombre del usuario si está disponible
    const char* userName = doc["user_name"] | "Usuario";
    Serial.print("👤 Bienvenido: ");
    Serial.println(userName);
    
    // Verificar accesos a cada área/LED
    JsonObject accesses = doc["accesses"];
    
    // Control de LED1 (Sala)
    if (accesses.containsKey("sala") || accesses.containsKey("led1")) {
      bool salaAccess = accesses["sala"] | accesses["led1"] | false;
      controlarLED(LED1, salaAccess, "Sala");
      led1State = salaAccess;
    }
    
    // Control de LED2 (Dormitorio)
    if (accesses.containsKey("dormitorio") || accesses.containsKey("led2")) {
      bool dormitorioAccess = accesses["dormitorio"] | accesses["led2"] | false;
      controlarLED(LED2, dormitorioAccess, "Dormitorio");
      led2State = dormitorioAccess;
    }
    
    // Control de LED3 (Cocina)
    if (accesses.containsKey("cocina") || accesses.containsKey("led3")) {
      bool cocinaAccess = accesses["cocina"] | accesses["led3"] | false;
      controlarLED(LED3, cocinaAccess, "Cocina");
      led3State = cocinaAccess;
    }
    
    // Si hay un array de LEDs a encender
    if (doc.containsKey("leds_to_turn_on")) {
      JsonArray leds = doc["leds_to_turn_on"];
      for (JsonVariant led : leds) {
        int ledNumber = led.as<int>();
        encenderLEDPorNumero(ledNumber);
      }
    }
    
    // Actualizar tiempo de última lectura
    lastCardRead = millis();
    
    // Feedback positivo
    accesoPermitido();
    
  } else {
    Serial.println("❌ Usuario no autorizado");
    accesoDenegado();
  }
}

// Controlar un LED específico
void controlarLED(int pin, bool estado, const char* nombre) {
  digitalWrite(pin, estado ? HIGH : LOW);
  Serial.print("💡 ");
  Serial.print(nombre);
  Serial.println(estado ? " - ENCENDIDO" : " - APAGADO");
}

// Encender LED por número
void encenderLEDPorNumero(int numero) {
  switch(numero) {
    case 1:
      digitalWrite(LED1, HIGH);
      led1State = true;
      Serial.println("💡 LED1 (Sala) - ENCENDIDO");
      break;
    case 2:
      digitalWrite(LED2, HIGH);
      led2State = true;
      Serial.println("💡 LED2 (Dormitorio) - ENCENDIDO");
      break;
    case 3:
      digitalWrite(LED3, HIGH);
      led3State = true;
      Serial.println("💡 LED3 (Cocina) - ENCENDIDO");
      break;
  }
}

// Apagar todos los LEDs
void apagarTodosLosLEDs() {
  digitalWrite(LED1, LOW);
  digitalWrite(LED2, LOW);
  digitalWrite(LED3, LOW);
  led1State = false;
  led2State = false;
  led3State = false;
  Serial.println("🔌 Todas las luces apagadas");
}

// Feedback de acceso permitido
void accesoPermitido() {
  // Patrón de buzzer para acceso permitido
  buzzerBeep(100);
  delay(100);
  buzzerBeep(100);
  
  // Parpadeo rápido de confirmación
  for(int i = 0; i < 2; i++) {
    if(led1State) digitalWrite(LED1, LOW);
    if(led2State) digitalWrite(LED2, LOW);
    if(led3State) digitalWrite(LED3, LOW);
    delay(100);
    if(led1State) digitalWrite(LED1, HIGH);
    if(led2State) digitalWrite(LED2, HIGH);
    if(led3State) digitalWrite(LED3, HIGH);
    delay(100);
  }
}

// Feedback de acceso denegado
void accesoDenegado() {
  // Patrón de buzzer para acceso denegado
  for(int i = 0; i < 3; i++) {
    buzzerBeep(50);
    delay(50);
  }
  
  // Parpadeo de todos los LEDs en rojo (simulado)
  for(int i = 0; i < 3; i++) {
    digitalWrite(LED1, HIGH);
    digitalWrite(LED2, HIGH);
    digitalWrite(LED3, HIGH);
    delay(100);
    digitalWrite(LED1, LOW);
    digitalWrite(LED2, LOW);
    digitalWrite(LED3, LOW);
    delay(100);
  }
}

// Feedback de error de conexión
void errorConexion() {
  // Patrón largo de buzzer
  buzzerBeep(500);
}

// Función para hacer sonar el buzzer
void buzzerBeep(int duration) {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(duration);
  digitalWrite(BUZZER_PIN, LOW);
}

// Función para alternar el estado de un LED (útil para control desde app móvil)
void toggleLED(int ledNumber) {
  switch(ledNumber) {
    case 1:
      led1State = !led1State;
      digitalWrite(LED1, led1State ? HIGH : LOW);
      break;
    case 2:
      led2State = !led2State;
      digitalWrite(LED2, led2State ? HIGH : LOW);
      break;
    case 3:
      led3State = !led3State;
      digitalWrite(LED3, led3State ? HIGH : LOW);
      break;
  }
}