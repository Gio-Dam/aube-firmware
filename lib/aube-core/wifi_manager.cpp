#include "wifi_manager.h"
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>

namespace WifiManager {

static WebServer server(80);
static bool s_inAPMode = false;

static String generateClaimToken() {
  char buf[33];
  snprintf(buf, sizeof(buf), "%08x%08x%08x%08x",
           esp_random(), esp_random(), esp_random(), esp_random());
  return String(buf);
}

static String escapeHtml(const String& input) {
  String out;
  out.reserve(input.length());
  for (unsigned int i = 0; i < input.length(); i++) {
    char c = input.charAt(i);
    if      (c == '&')  out += "&amp;";
    else if (c == '<')  out += "&lt;";
    else if (c == '>')  out += "&gt;";
    else if (c == '"')  out += "&quot;";
    else if (c == '\'') out += "&#39;";
    else                out += c;
  }
  return out;
}

bool connect(const String& ssid, const String& pass, std::function<void()> onTick) {
  Serial.print("Connexion WiFi: ");
  Serial.println(ssid);
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.c_str());
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 30000) {
    onTick();
    delay(20);
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("WiFi connecté. IP: " + WiFi.localIP().toString());
    return true;
  }
  Serial.println("Échec connexion WiFi.");
  return false;
}

void startAP(const APConfig& cfg,
             std::function<void(const String&, const String&, const String&)> onSaved) {
  Serial.println("Scan réseaux...");
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(100);
  int n = WiFi.scanNetworks();
  String options = "";
  if (n == 0) {
    options = "<option disabled>Aucun réseau trouvé</option>";
  } else {
    for (int i = 0; i < n; ++i) {
      options += "<option value=\"" + WiFi.SSID(i) + "\">" +
                 WiFi.SSID(i) + " (" + String(WiFi.RSSI(i)) + "dBm)</option>";
    }
  }

  WiFi.mode(WIFI_AP);
  IPAddress apIP(192, 168, 4, 1);
  WiFi.softAPConfig(apIP, apIP, IPAddress(255, 255, 255, 0));
  WiFi.softAP("CommUnic8-Setup");
  Serial.println("AP IP: " + WiFi.softAPIP().toString());

  if (MDNS.begin("setup")) Serial.println("mDNS: http://setup.local");

  server.on("/", HTTP_GET, [options]() {
    String html = R"HTML(<!DOCTYPE html><html lang="fr"><head><meta charset="UTF-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>AUBE - Configuration</title><style>:root{--bg:#f4f4f5;--card:#ffffff;--text:#09090b;--muted:#71717a;--border:#e4e4e7;--primary:#09090b;--radius:12px}@media(prefers-color-scheme:dark){:root{--bg:#09090b;--card:#18181b;--text:#fafafa;--muted:#a1a1aa;--border:#27272a;--primary:#fafafa}}body{font-family:'Inter',-apple-system,sans-serif;background-color:var(--bg);color:var(--text);display:flex;justify-content:center;align-items:center;min-height:100vh;margin:0;padding:20px;box-sizing:border-box}.container{background-color:var(--card);border:1px solid var(--border);border-radius:var(--radius);padding:40px 32px;width:100%;max-width:400px;text-align:center}.logo-svg{width:80px;height:auto;margin-bottom:24px;color:var(--text)}h2{margin:0 0 8px;font-size:20px;font-weight:600}p{color:var(--muted);font-size:14px;margin-bottom:32px;line-height:1.5}.input-group{margin-bottom:16px;text-align:left}select,input[type="password"]{width:100%;padding:12px 16px;border-radius:8px;border:1px solid var(--border);background-color:var(--bg);color:var(--text);font-size:15px;box-sizing:border-box;outline:none}input[type="submit"]{width:100%;padding:12px;margin-top:8px;border-radius:8px;border:none;background-color:var(--primary);color:var(--bg);font-size:15px;font-weight:500;cursor:pointer}</style></head><body><div class="container"><svg class="logo-svg" viewBox="0 0 430.58 430.54" xmlns="http://www.w3.org/2000/svg"><path fill="currentColor" fill-rule="evenodd" d="m430.58,283.73v146.81H0V0h430.57v172.68c-24.85-4.42-53.11-6.91-82.97-6.91-100.06,0-181.44,27.97-181.44,62.43s81.37,62.43,181.44,62.43c29.86,0,58.12-2.48,82.97-6.91h.01Zm-233.18,6.91c-100.07,0-181.44,27.99-181.44,62.43s81.37,62.45,181.44,62.45,181.44-27.99,181.44-62.45-81.37-62.43-181.44-62.43Z"/></svg><h2>Connexion Wi-Fi</h2><p>Connectez votre lampe à votre réseau domestique pour la contrôler.</p><form action="/save" method="POST"><div class="input-group"><select name="ssid" required><option value="" disabled selected>Sélectionnez votre réseau...</option>)HTML" +
                options +
                R"HTML(</select></div><div class="input-group"><input type="password" name="pass" placeholder="Mot de passe" required></div><input type="submit" value="Connecter la lampe"></form></div></body></html>)HTML";
    server.send(200, "text/html", html);
  });

  server.on("/save", HTTP_POST, [cfg, onSaved]() {
    String ssid = server.arg("ssid");
    String pass = server.arg("pass");
    ssid.trim();
    if (ssid.length() == 0) { server.send(400, "text/plain", "SSID requis."); return; }

    String claimToken = generateClaimToken();
    String claimUrl = cfg.apiBaseUrl + "/claim?deviceId=" + cfg.chipId + "&token=" + claimToken;
    String safeSsid = escapeHtml(ssid);

    String html = R"HTML(<!DOCTYPE html><html lang="fr"><head><meta charset="UTF-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>AUBE - Succès</title><style>:root{--bg:#f4f4f5;--card:#ffffff;--text:#09090b;--muted:#71717a;--border:#e4e4e7;--primary:#09090b;--radius:12px}@media(prefers-color-scheme:dark){:root{--bg:#09090b;--card:#18181b;--text:#fafafa;--muted:#a1a1aa;--border:#27272a;--primary:#fafafa}}body{font-family:'Inter',-apple-system,sans-serif;background-color:var(--bg);color:var(--text);display:flex;justify-content:center;align-items:center;min-height:100vh;margin:0;padding:20px;box-sizing:border-box}.container{background-color:var(--card);border:1px solid var(--border);border-radius:var(--radius);padding:40px 32px;width:100%;max-width:400px;text-align:center}.logo-svg{width:80px;height:auto;margin-bottom:24px;color:var(--text)}h2{margin:0 0 12px;font-size:20px;font-weight:600}p{color:var(--muted);font-size:15px;line-height:1.5;margin:0}b{color:var(--text);font-weight:600}.spinner{margin:28px auto 0;width:32px;height:32px;border:3px solid var(--border);border-top-color:var(--text);border-radius:50%;animation:spin 1s linear infinite}.btn{display:inline-block;width:100%;box-sizing:border-box;margin-top:24px;padding:12px 16px;border-radius:8px;background-color:var(--primary);color:var(--bg);font-size:15px;font-weight:500;text-decoration:none}@keyframes spin{0%{transform:rotate(0deg)}100%{transform:rotate(360deg)}}</style></head><body><div class="container"><svg class="logo-svg" viewBox="0 0 430.58 430.54" xmlns="http://www.w3.org/2000/svg"><path fill="currentColor" fill-rule="evenodd" d="m430.58,283.73v146.81H0V0h430.57v172.68c-24.85-4.42-53.11-6.91-82.97-6.91-100.06,0-181.44,27.97-181.44,62.43s81.37,62.43,181.44,62.43c29.86,0,58.12-2.48,82.97-6.91h.01Zm-233.18,6.91c-100.07,0-181.44,27.99-181.44,62.43s81.37,62.45,181.44,62.45,181.44-27.99,181.44-62.45-81.37-62.43-181.44-62.43Z"/></svg><h2>Configuration réussie</h2><p>La lampe redémarre pour se connecter à :<br><br><b>)HTML" +
                safeSsid +
                R"HTML(</b></p><p style="margin-top:16px;font-size:13px;" id="status-msg">En attente du retour d'Internet...</p><div class="spinner"></div><a class="btn" href=")HTML" +
                claimUrl +
                R"HTML(">Continuer vers AUBE</a></div><script>(function(){var t=")HTML" +
                claimUrl +
                R"HTML(";var r=false;function tryR(){if(r)return;fetch(")HTML" +
                cfg.apiBaseUrl +
                R"HTML(/favicon.ico?_="+Date.now(),{mode:"no-cors",cache:"no-store"}).then(function(){r=true;document.getElementById("status-msg").textContent="Redirection...";window.location.href=t;}).catch(function(){});}setTimeout(function(){tryR();setInterval(tryR,2000);},3500);})();</script></body></html>)HTML";

    server.send(200, "text/html", html);
    onSaved(ssid, pass, claimToken);
    delay(2000);
    ESP.restart();
  });

  server.begin();
  s_inAPMode = true;
}

void handleClient() {
  server.handleClient();
}

bool isInAPMode() {
  return s_inAPMode;
}

bool handleDisconnection(bool& provisioned, int& failedAttempts, int maxFailures,
                          unsigned long& lastAttemptMs,
                          std::function<void()> onTick,
                          std::function<void()> onMaxFailures) {
  onTick();
  unsigned long now = millis();
  if (now - lastAttemptMs < 5000) return false;
  lastAttemptMs = now;
  failedAttempts++;
  Serial.printf("Reconnexion WiFi %d/%d\n", failedAttempts, maxFailures);
  if (failedAttempts >= maxFailures) {
    provisioned = false;
    WiFi.disconnect();
    onMaxFailures();
    return false;
  }
  WiFi.disconnect();
  WiFi.reconnect();
  return false;
}

} // namespace WifiManager
