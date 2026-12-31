#include "ota_manager.h"
#include "nvs_manager.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <ArduinoJson.h>

namespace OtaManager {

void checkForUpdates(const String& deviceId,
                     const String& version,
                     const String& apiBaseUrl,
                     std::function<void(const String&)> log,
                     std::function<void(int, int)> onProgress) {
  if (WiFi.status() != WL_CONNECTED) return;

  WiFiClientSecure secureClient;
  secureClient.setInsecure();

  HTTPClient http;
  String url = apiBaseUrl + "/api/ota?deviceId=" + deviceId + "&version=" + version;
  log("Vérification OTA: " + url);
  http.begin(secureClient, url);
  int httpCode = http.GET();

  if (httpCode != HTTP_CODE_OK) {
    log("Erreur HTTP OTA: " + String(httpCode));
    http.end();
    return;
  }

  String payload = http.getString();
  http.end();

  JsonDocument doc;
  deserializeJson(doc, payload);

  if (doc["updateAvailable"].as<bool>() != true || !doc["downloadUrl"].is<String>()) {
    log("Aucune mise à jour disponible.");
    return;
  }

  String downloadUrl = doc["downloadUrl"].as<String>();
  log("Mise à jour disponible: " + downloadUrl);

  httpUpdate.onProgress(onProgress);
  httpUpdate.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  WiFiClientSecure updateClient;
  updateClient.setInsecure();
  t_httpUpdate_return ret = httpUpdate.update(updateClient, downloadUrl);

  switch (ret) {
    case HTTP_UPDATE_FAILED:
      log("Erreur OTA: " + httpUpdate.getLastErrorString());
      break;
    case HTTP_UPDATE_NO_UPDATES:
      log("Aucune mise à jour.");
      break;
    case HTTP_UPDATE_OK:
      log("Mise à jour OK. Redémarrage...");
      NvsManager::saveJustUpdated(true);
      ESP.restart();
      break;
  }
}

} // namespace OtaManager
