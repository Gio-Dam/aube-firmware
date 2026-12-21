#include <Arduino.h>
#include <IRrecv.h>
#include <IRremoteESP8266.h>
#include <IRutils.h>

#define IR_RECV_PIN 4

IRrecv irRecv(IR_RECV_PIN, 1024, 50, true);
decode_results results;

unsigned long lastHeartbeat = 0;
unsigned long counter = 0;

void setup() {
  Serial.begin(115200);
  delay(3000);  // laisse le moniteur serie se connecter
  Serial.println("\n=== IR Discovery ===");
  Serial.printf("GPIO IR: %d\n", IR_RECV_PIN);
  irRecv.enableIRIn();
  Serial.println("Pret. Appuie sur un bouton de la telecommande.");
}

void loop() {
  if (millis() - lastHeartbeat > 2000) {
    lastHeartbeat = millis();
    counter++;
    Serial.printf("[heartbeat %lu] en attente IR...\n", counter);
  }

  if (irRecv.decode(&results)) {
    if (!results.repeat) {
      Serial.printf(">>> Code: 0x%08X  (protocole: %s)\n",
        (uint32_t)results.value,
        typeToString(results.decode_type, false).c_str());
    }
    irRecv.resume();
  }
}
