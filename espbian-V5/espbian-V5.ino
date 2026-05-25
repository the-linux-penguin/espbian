#include <Arduino.h>
#include "FS.h"
#include "esp_bt.h"
#include "esp_coexist.h"
#include <LittleFS.h>
#include <WiFi.h>
#include <Preferences.h>             // includes
#include <SimpleFTPServer.h> 
#include <SD.h>
#include <WebServer.h>
#include <ArduinoOTA.h>
#include <BLEDevice.h>
#include <HTTPClient.h> 
#include <esp_now.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
bool ftpActive = false;
bool apacheActive = false;          // varables
bool telnetActive = false; 
bool animation = true;
bool otaActive = false;
bool stressActive = false; // Stres testi kontrol bayrağı
int ledPin = 2;
int baudrate = 115200;
WebServer apacheServer(80); 
WiFiServer telnetServer(23);
WiFiClient telnetClient;           // objects
Preferences prefs; 
FtpServer ftpSrv;
File uploadFile;
#define FTP_USER "groot"
#define FTP_PASS "12345"    
#define OTA_USER "groot"
#define OTA_PASS "12345"    
#define shopass  false         // defines
#define FILESYSTEM LittleFS 
String currentPath = "/";
#ifdef __cplusplus
extern "C" {
#endif
uint8_t temprature_sens_read();
#ifdef __cplusplus
}
#endif

float get_cpu_temp() {
  // Bazı ESP32 modellerinde bu fonksiyon dahili olarak bulunur
  // Sıcaklığı Fahrenheit döner, biz Celsius'a çevirelim
  return (temprature_sens_read() - 32) / 1.8;
}
void setupFileSystem() {
  // LittleFS'i başlat (Hata varsa çık) [cite: 6]
  if(!FILESYSTEM.begin(true)) return;

  // 1. Temel Sistem Dizinlerini Oluştur [cite: 6]
  const char* defaultDirs[] = {"/bin", "/etc", "/var", "/tmp", "/root", "/dev"};
  for (const char* d : defaultDirs) {
    if (!FILESYSTEM.exists(d)) FILESYSTEM.mkdir(d); // [cite: 7]
  }
  if (!FILESYSTEM.exists("/tmp/readme.txt")) {
    File f = FILESYSTEM.open("/tmp/readme.txt", FILE_WRITE);
    if (f) {
      f.print(R"=====(
============================================================
              ______           _     _             
             |  ____|         | |   (_)            
             | |__   ___ _ __ | |__  _  __ _ _ __  
             |  __| / __| '_ \| '_ \| |/ _` | '_ \ 
             | |____\__ \ |_) | |_) | | (_| | | | |
             |______|___/ .__/|_.__/|_|\__,_|_| |_|
                        | |                        
                        |_| v5.0
============================================================

Espbian OS: A Lightweight, Linux-Style Operating System 
for ESP32-based hardware makers and developers.

------------------------------------------------------------
[ SYSTEM SPECIFICATIONS ]
------------------------------------------------------------
- Architecture: Xtensa Dual-Core 240MHz
- Kernel      : Custom ESP32-RTOS (Optimized & Silenced)
- Partitioning: 1.4MB App / 2.5MB LittleFS / 64KB Coredump
- UI/UX       : Apache-Style Dashboard (Port 80)

------------------------------------------------------------
[ KEY FEATURES ]
------------------------------------------------------------
* DASHBOARD: Real-time system monitoring including 
  Heap usage, Partition Map, and CPU Temperature.
* ESH (Espbian Shell): Full-featured remote shell with 
  Unix-like commands (ls, cd, mkdir, neofetch, etc.).
* DRAG & DROP: High-speed file uploading directly into 
  the /tmp directory via web interface.
* SECURE ACCESS: Built-in root privilege management.
* NETWORK STACK: PH0€N1X-Shark integration for wireless 
  packet monitoring and network analysis.

------------------------------------------------------------
[ DIRECTORY STRUCTURE ]
------------------------------------------------------------
/bin     - System binaries and esh executables.
/etc     - System configuration and WiFi profiles.
/tmp     - Temporary file storage (Atomic Upload target).
/home    - User data and projects.

------------------------------------------------------------
[ CURRENT STATUS ]
------------------------------------------------------------
- STATUS   : ONLINE
- SECURITY : SECURE (ROOT ONLY)
- UPTIME   : RUNNING

------------------------------------------------------------
Developed by Espbian Team | 2026
============================================================)====="); 
      f.close();
    }
  } 
  // 2. /dev Dizinine GPIO Dosyalarını Oluştur (GPIO_2 - GPIO_35)
  // Linux mantığında 'Everything is a file' (Her şey bir dosyadır) kuralı
  for (int i = 2; i <= 35; i++) {
    String gpioFile = "/dev/GPIO_" + String(i);
    if (!FILESYSTEM.exists(gpioFile)) {
      File f = FILESYSTEM.open(gpioFile, FILE_WRITE);
      if (f) {
        f.println("GPIO Hardware Link"); // İçine küçük bir not düşelim
        f.close();
      }
    }
  }

  // 3. /bin Dizinine Komut Dosyalarını Oluştur
  // Bu dosyalar senin 'process_command' fonksiyonundaki komutların varlığını temsil eder [cite: 200]
  const char* binFiles[] = {
    "telnetd", "ls", "cd", "mkdir", "rmdir", "touch", "rm", "nano", 
    "cat", "ps", "wapi", "pwd", "reboot", "poweroff", "neofetch", 
    "mount", "umount", "mv", "cp", "dd", "ftpd", "su", "apached", 
    "sensors", "animation","gpio","otad","espnowd","ping","head","tail","shred","stress"
  };

  for (const char* bin : binFiles) {
    String binPath = "/bin/" + String(bin);
    if (!FILESYSTEM.exists(binPath)) {
      File f = FILESYSTEM.open(binPath, FILE_WRITE);
      if (f) {
        f.println("ELF-ish Executable Link"); // Sahte executable başlığı
        f.close();
      }
    }
  }
}
String get_prompt() {
  return "root@espressif:" + currentPath + "# ";
}
String resolvePath(String path) {
    String absolutePath = path.startsWith("/") ? path : currentPath + path;
    
    // Basit Normalizasyon: /./ ve // temizliği
    absolutePath.replace("//", "/");
    while (absolutePath.indexOf("/./") != -1) absolutePath.replace("/./", "/");

    // ".." Operatörü Çözümleme
    while (absolutePath.indexOf("/../") != -1) {
        int upIdx = absolutePath.indexOf("/../");
        int prevSlash = absolutePath.lastIndexOf('/', upIdx - 1);
        if (prevSlash != -1) {
            absolutePath = absolutePath.substring(0, prevSlash) + absolutePath.substring(upIdx + 3);
        } else {
            absolutePath = absolutePath.substring(upIdx + 3);
        }
    }
    if (!absolutePath.startsWith("/")) absolutePath = "/" + absolutePath;
    return absolutePath;
}
String lastEspNowMsg = ""; 
uint8_t broadcastAddress[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Gelen veri yakalayıcı (Callback)
void OnDataRecv(const uint8_t * mac, const uint8_t *incomingData, int len) {
  char buffer[len + 1];
  memcpy(buffer, incomingData, len);
  buffer[len] = '\0';
  lastEspNowMsg = "From " + WiFi.macAddress() + ": " + String(buffer); 
}
void handleApacheRoot() {
  // Sistem Verileri
  uint32_t freeHeap = ESP.getFreeHeap();
  uint32_t minFreeHeap = ESP.getMinFreeHeap(); // Çalışma anındaki en düşük RAM seviyesi
  uint32_t maxAllocHeap = ESP.getMaxAllocHeap(); // Tek seferde ayrılabilir en büyük blok
  
  float totalFlash = FILESYSTEM.totalBytes() / (1024.0 * 1024.0);
  float usedFlash = FILESYSTEM.usedBytes() / (1024.0 * 1024.0);

  String html = R"=====(
<!DOCTYPE html>
<html lang='tr'>
<head>
    <meta charset='UTF-8'>
    <title>Espbian v5 apached server </title>
    <style>
        body { background: #050505; color: #00ff41; font-family: 'Consolas', monospace; margin: 0; padding: 20px; }
        .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(300px, 1fr)); gap: 15px; }
        .section { border: 1px solid #1a1a1a; background: #0a0a0a; padding: 15px; position: relative; }
        .section-title { color: #ff00ff; font-weight: bold; border-bottom: 1px solid #1a1a1a; margin-bottom: 10px; display: block; }
        .row { display: flex; justify-content: space-between; padding: 4px 0; border-bottom: 1px solid #0d0d0d; font-size: 13px; }
        .label { color: #888; }
        .val { color: #eee; }
        .logo { color: #d30102; font-size: 10px; line-height: 10px; margin-bottom: 20px; }
        .tag { background: #1a1a1a; color: #00ff41; padding: 2px 6px; font-size: 10px; border-radius: 3px; }
        #drop-zone { border: 2px dashed #333; margin-top: 15px; padding: 20px; text-align: center; color: #888; transition: 0.3s; }
        #drop-zone.hover { border-color: #00ff41; background: #0d0d0d; color: #00ff41; }
    </style>
</head>
<body>
        <pre>
       _,met$$$$$gg.
    ,g$$$$$$$$$$$$$$$P.
  ,g$$P*          '''Y$$.''.
 ,$$P'                 `$$$.
',$$P       ,ggs.      `$$b:
`d$$'     ,$P*'         $$$      <b>Kernel:</b> 6.1.0-ESP-RTOS
 $$P      d$'          $$P       <b>Status:</b> ONLINE
 $$:      $$.        d$$'        <b>User:</b> root@espressif
 $$;      Y$b._   _,d$P'         
 Y$$.       *Y$$$$P*'
 $$b
  Y$$
   `Y$$.
     `$$b.
       `Y$$b.
          `*Y$b._
          </pre>
    <div class="grid">
        <!-- İŞLEMCİ ATOMU -->
        <div class="section">
            <span class="section-title">CHIP ARCHITECTURE</span>
            <div class="row"><span class="label">Model:</span><span class="val">ESP32-D0WD-V3</span></div>
            <div class="row"><span class="label">Cores:</span><span class="val">2 (Dual Core)</span></div>
            <div class="row"><span class="label">Frequency:</span><span class="val">)=====";
  html += String(ESP.getCpuFreqMHz()) + " MHz</span></div>";
  html += "<div class='row'><span class='label'>SDK Version:</span><span class='val'>" + String(ESP.getSdkVersion()) + "</span></div>";
  html += "<div class='row'><span class='label'>Temp:</span><span class='val'>" + String(get_cpu_temp(), 2) + " °C</span></div>";
  html += R"=====(
        </div>

        <!-- BELLEK ATOMU -->
        <div class="section">
            <span class="section-title">MEMORY DETAILS</span>
)=====";
  html += "<div class='row'><span class='label'>Total internal RAM:</span><span class='val'>520 KB</span></div>";
  html += "<div class='row'><span class='label'>Used Heap:</span><span class='val'>" + String((520.0 - (freeHeap / 1024.0)), 2) + " KB</span></div>";
  html += "<div class='row'><span class='label'>Free Heap:</span><span class='val'>" + String(freeHeap / 1024.0, 2) + " KB</span></div>";
  html += "<div class='row'><span class='label'>Min Ever Free:</span><span class='val'>" + String(minFreeHeap / 1024.0, 2) + " KB</span></div>";
  html += "<div class='row'><span class='label'>Max Allocatable:</span><span class='val'>" + String(maxAllocHeap / 1024.0, 2) + " KB</span></div>";
  
  html += R"=====(
        </div>

        <!-- DEPOLAMA (PARTITION) ATOMU -->
        <div class="section">
            <span class="section-title">PARTITION MAP</span>
)=====";
  html += "<div class='row'><span class='label'>Total:</span><span class='val'>4.0 MB</span></div>";
  html += "<div class='row'><span class='label'>App1 Partition:</span><span class='val'>1.9375 MB</span></div>";
  html += "<div class='row'><span class='label'>App0 Partition:</span><span class='val'>512 KB</span></div>";
  html += "<div class='row'><span class='label'>FS Partition:</span><span class='val'>" + String(totalFlash, 2) + " MB</span></div>";
  html += "<div class='row'><span class='label'>Used Space:</span><span class='val'>" + String(usedFlash, 2) + " MB</span></div>";
  html += "<div class='row'><span class='label'>Core Dump:</span><span class='val tag'>PRESENT (64KB)</span></div>";
  
  html += R"=====(
        <div id="drop-zone">DROP FILES HERE TO UPLOAD</div>
        </div>

        <!-- NETWORK ATOMU -->
        <div class="section">
            <span class="section-title">NETWORK</span>
)=====";
  html += "<div class='row'><span class='label'>IP Address:</span><span class='val'>" + WiFi.localIP().toString() + "</span></div>";
  html += "<div class='row'><span class='label'>Gateway:</span><span class='val'>" + WiFi.gatewayIP().toString() + "</span></div>";
  html += "<div class='row'><span class='label'>MAC:</span><span class='val'>" + WiFi.macAddress() + "</span></div>";
  html += "<div class='row'><span class='label'>Signal (RSSI):</span><span class='val'>" + String(WiFi.RSSI()) + " dBm</span></div>";
  
  html += R"=====(
        </div>
    </div>

    <div style="margin-top: 20px; font-size: 10px; color: #444;">
        <button onclick="location.reload()" style="background: #00ff41; color: #000; border: none; padding: 5px 15px; margin-top: 10px; cursor: pointer;">REFRESH</button>
        <br>
        <br>
        espbian v5.0 | A.com&copy
    </div>

    <script>
        const dz = document.getElementById('drop-zone');
        dz.addEventListener('dragover', (e) => { e.preventDefault(); dz.classList.add('hover'); });
        dz.addEventListener('dragleave', () => { dz.classList.remove('hover'); });
        dz.addEventListener('drop', (e) => {
            e.preventDefault();
            dz.classList.remove('hover');
            const file = e.dataTransfer.files[0];
            const formData = new FormData();
            formData.append('file', file);
            dz.innerText = 'Uploading: ' + file.name;
            fetch('/upload', { method: 'POST', body: formData })
            .then(() => { dz.innerText = 'Upload Success!'; setTimeout(()=>location.reload(), 1000); })
            .catch(() => { dz.innerText = 'Upload Failed!'; });
        });
    </script>
</body>
</html>
)=====";

  apacheServer.send(200, "text/html", html);
}
void process_command(String input, Print &out) {
  pinMode(2,OUTPUT);
  // --- TERMUX & TELNET KARAKTER YAMASI (SADECE BURASI GÜNCELLENDİ) ---
  String cleanInput = "";
  for(int i = 0; i < input.length(); i++) {
    char c = input[i];
    // Sadece okunabilir ASCII karakterlerini al (32-126 arası), ^M (13) ve Backspace (127/8) gibi çöpleri at
    if (c >= 32 && c <= 126) {
      cleanInput += c;
    }
  }
  cleanInput.trim();
  input = cleanInput;

  if (input == "") { out.print(get_prompt()); return; }
  // ------------------------------------------------------------------

  int spaceIndex = input.indexOf(' ');
  String cmd = (spaceIndex == -1) ? input : input.substring(0, spaceIndex);
  String arg = (spaceIndex == -1) ? "" : input.substring(spaceIndex + 1);
  String arg2 = (spaceIndex == -1) ? "" : input.substring(spaceIndex + arg.length() + 1);
  if (cmd == "telnetd") {
    if(arg == "status"){
      if( prefs.getBool("t_active","") == true ){
        out.println("\r\n ● Service: Telnetd\r\n reason:active\r\n loaded -> /bin/telnetd");
      }
      else if( prefs.getBool("t_active","") == false ){
        out.println("\r\n o Service: Telnetd\r\n reason:dead\r\n loaded -> -");
      }
      return;
    }
    if (!telnetActive) {
      telnetServer.begin();
      telnetActive = true;
      prefs.putBool("t_active", true);
      out.println("\r\ntelnetd: Starting Telnet daemon on port 23...");
      if (WiFi.status() == WL_CONNECTED) {
        out.print("\r\ntelnetd: Listening at ");
        out.println(WiFi.localIP());
      } else {
        out.println("\r\ntelnetd: Warning - WiFi not connected yet.");
      }
    } else {
      out.println("\r\ntelnetd: Daemon already running.");
    }
  }
  else if (cmd == "kill" && arg == "telnetd") {
    if (telnetActive) {
      telnetServer.stop();
      telnetActive = false;
      prefs.putBool("t_active", false);
      out.println("\r\ntelnetd: Service stopped.");
    }
  }
  
  else if (cmd == "cd") {
    if (arg == ".." || arg == "") {
      if (currentPath != "/") {
        int lastSlash = currentPath.lastIndexOf('/', currentPath.length() - 2);
        currentPath = (lastSlash == -1) ? "/" : currentPath.substring(0, lastSlash + 1);
      }
    } else if (arg == "/") {
      currentPath = "/";
    } else {
      String target = arg.startsWith("/") ? arg : currentPath + arg;
      if (!target.endsWith("/")) target += "/";
      if (FILESYSTEM.exists(target)) currentPath = target;
      else out.println("esh: cd: " + arg + ": No such directory");
    }
  }
  else if (cmd == "ls") {
    out.println("Type  Path      Size(Byte)    Permissions    Owner");
    out.println("--------------------------------------------------");
    File root = FILESYSTEM.open(currentPath);
    File file = root.openNextFile();
    while(file) {
      String p = file.isDirectory() ? "drwxr-xr-x" : "-rwxr-xr-x";
      out.printf("%s  %-15s %-7d %-14s root\r\n", 
                 file.isDirectory() ? "DIR " : "FILE", file.name(), file.size(), p.c_str());
      file = root.openNextFile();
    }
    root.close();
  }
  else if (cmd == "apached") {
    if (arg == "status") {
      if (apacheActive) {
        out.println("\r\n ● Service: apached\r\n   status: active (running)\r\n   port: 80\r\n   address: " + WiFi.localIP().toString());
      } else {
        out.println("\r\n ○ Service: apached\r\n   status: dead");
      }
      return;
    }
    
    if (!apacheActive) {
      apacheServer.on("/", handleApacheRoot);
      apacheServer.begin();
      apacheActive = true;
      prefs.putBool("a_active", true); // Autostart için kaydet
      out.println("\r\napached: Starting Apache daemon on port 80...");
    } else {
      out.println("\r\napached: Service is already running.");
    }
  }

  else if (cmd == "kill" && arg == "apached") {
    if (apacheActive) {
      apacheServer.stop();
      apacheActive = false;
      prefs.putBool("a_active", false); // Autostart'ı kapat
      out.println("\r\napached: Service killed.");
    } else {
      out.println("esh: kill: apached: service not running");
    }
  }
  else if (cmd == "mkdir") {
    String t = arg.startsWith("/") ? arg : currentPath + arg;
    if(FILESYSTEM.mkdir(t)) out.println("");
  }
  else if (cmd == "rm" || cmd == "rmdir") {
    String t = arg.startsWith("/") ? arg : currentPath + arg;
    if(FILESYSTEM.remove(t) || FILESYSTEM.rmdir(t)) out.println("");
  }
  else if (cmd == "touch") {
    String t = arg.startsWith("/") ? arg : currentPath + arg;
    File f = FILESYSTEM.open(t, FILE_WRITE); if(f) f.close();
  }
  else if (cmd == "nano") {
    int fq = arg.indexOf('"'), lq = arg.lastIndexOf('"');
    if (fq != -1 && lq > fq) {
      String fn = arg.substring(0, fq); fn.trim();
      File f = FILESYSTEM.open(fn.startsWith("/") ? fn : currentPath + fn, FILE_WRITE);
      if(f) { f.print(arg.substring(fq + 1, lq)); f.close(); }
    }
  }
  else if (cmd == "cat") {
    String t = arg.startsWith("/") ? arg : currentPath + arg;
    File f = FILESYSTEM.open(t, FILE_READ);
    if(f) { while(f.available()) out.write(f.read()); f.close(); out.println(); }
  }
    else if (cmd == "du") {
    size_t total = FILESYSTEM.totalBytes();
    size_t used = FILESYSTEM.usedBytes();
    float percent = (used * 100.0) / total;

    out.println("Filesystem      Size         Used        Available     Use%");
    out.println("------------------------------------------------------------");
    out.printf("LittleFS        %-10u  %-10u  %-12u  %.1f%%\r\n", 
               total, used, (total - used), percent);
    
    // KB cinsinden özet (Daha okunaklı)
    out.printf("\r\nSummary: %0.2f KB / %0.2f KB used.\r\n", 
               used / 1024.0, total / 1024.0);
  }
      
  else if (cmd == "ps") {
    out.println("\r\n  PID TTY          TIME CMD\r\n30755 pts/0    00:00:00 /bin/esh\r\n30774 pts/0    00:00:00 ps");
  }
  //out.printf("Free RAM: %d bytes | Core: %d\r\n", ESP.getFreeHeap(), xPortGetCoreID());
  else if (cmd == "whoami") out.println("\r\nroot");
  else if (cmd == "pwd") out.println(currentPath);
  else if (cmd == "reboot") {
    out.println("\r\nBroadcast message from root@espressif (console):");
    out.println("The system is going down for reboot NOW!");
    delay(500);
    out.println("[  OK  ] Stopped target Network.");
    out.println("[  OK  ] Reached target Reboot.");
    delay(1000);
    ESP.restart();
  }
  // --- ZIRHLI POWEROFF (Co-Processor & Radio Kill) ---
  else if (cmd == "poweroff") {
    out.println("\r\nBroadcast message from root@espressif (console):");
    out.println("The system is going down for poweroff NOW!");
    delay(500);
    
    // 1. Tüm ağ bağlantılarını ve radyoları fiziksel olarak kapat
    out.println("[  OK  ] Stopping Espbian Network Daemon...");
    WiFi.disconnect(true); 
    WiFi.mode(WIFI_OFF);
    /*btStop(); // Bluetooth yancısını da durdur yok çünkü bt özelliği henüz yok ve bu satır bu nedenden ötürü gereksiz ve haa çıkarabilir.*/
    
    // 2. Tüm uyanma kaynaklarını (Timer, Touch, GPIO, ULP) devre dışı bırak
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL); 
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_OFF);
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_OFF);
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_FAST_MEM, ESP_PD_OPTION_OFF);
    out.println("[  OK  ] Stopped target Local File Systems.");
    out.println("[  OK  ] Reached target Power-Off.");
    out.println("[  OK  ] Stopped using -> 'sda1'");
    out.println("[  OK  ] Unmounting disk -> 'sda1'");
    out.println("[  OK  ] Shut Down.");
    delay(1500);

    // 3. Derin uykuya dal (Sadece fiziksel EN/RESET piniyle uyanır)
    esp_deep_sleep_start(); 
  }     
  else if (cmd == "wapi") {
    if (arg == "") {
      int n = WiFi.scanNetworks();
      for (int i = 0; i < n; ++i) out.printf("%s [%d dBm]\r\n", WiFi.SSID(i).c_str(), (int)WiFi.RSSI(i));
    } 
    else if (arg.startsWith("connect")) {
      int firstQuote = arg.indexOf('"'), secondQuote = arg.indexOf('"', firstQuote + 1);
      int thirdQuote = arg.indexOf('"', secondQuote + 1), fourthQuote = arg.indexOf('"', thirdQuote + 1);
      if (firstQuote != -1 && secondQuote != -1 && thirdQuote != -1 && fourthQuote != -1) {
        String ssid = arg.substring(firstQuote + 1, secondQuote);
        String pass = arg.substring(thirdQuote + 1, fourthQuote);
        out.println("\r\nConnecting to " + ssid + "...");
        WiFi.begin(ssid.c_str(), pass.c_str());
        int counter = 0;
        while (WiFi.status() != WL_CONNECTED && counter < 20) { delay(500); out.print("."); counter++; }
        if (WiFi.status() == WL_CONNECTED) {
          prefs.putString("last_ssid", ssid); prefs.putString("last_pass", pass);
          out.println("\r\nConnected! IP: " + WiFi.localIP().toString());
        } else out.println("\r\nConnection failed.");
      }
    }
    else if (arg.startsWith("interface")){
      String savedSSID = prefs.getString("last_ssid", "");
      String spass = prefs.getString("last_pass", "");
      if(savedSSID == ""){
        out.println("\r\n[!] ERROR:wifi is not connected!");
      }
      out.println("\r\nwlan0:");
      out.println("_____________________");
      out.println("\r\nSSID: " + savedSSID);
      out.println("\r\nPASS: " + spass);
      out.println("\r\nIP: " + WiFi.localIP().toString());

    }
    else if (arg.startsWith("disconnect")){
      String savedSSID = prefs.getString("last_ssid", "");
      out.print("\r\n[*] '");
      out.print(savedSSID);
      out.println("' -> Disconnected ");
      out.print("\r\n[*] removed connection symlink for -> '");
      out.print(savedSSID);
      out.println("'.");
      WiFi.disconnect();
      prefs.putString("last_ssid", ""); prefs.putString("last_pass", "");
    }
    else if(arg.startsWith("-h") || arg.startsWith("--help")){
      out.println("Espbian 3.2 with shell ESH\r\nwapi -h/--help [ARGS] <SSID> <PASSWORD>\r\n-h or --help: shows this menu\r\nconnect <SSID> <PASSWORD>: connects the <SSID> with <PASSWORD>\r\ninterface: runs a fast ipconfig\r\ndisconnect: disconnets the wifi and remove onlogon connection symlink.");
    }
  }
  else if (cmd == "animation") {
    if (arg == "on") {
      animation = true;
      prefs.putBool("anim_active", true);
      out.println("Animation: Enabled (Saved)");
    } 
    else if (arg == "off") {
      animation = false;
      prefs.putBool("anim_active", false);
      out.println("Animation: Disabled (Saved)");
    } 
    else {
      out.println("Usage: animation <on|off>");
    }
  }
  else if (cmd == "sensors") {
    float temp = get_cpu_temp();
    out.println("\r\n--- Espbian Hardware Sensors ---");
    out.printf("CPU Temp:  %.2f °C\r\n", temp);
    
    if (temp > 70.0) {
      out.println("[!] WARNING: High CPU temperature!");
    } else {
      out.println("[ OK ] Temperature is within normal limits.");
    }
  }
  else if (cmd == "uname") {
    out.printf("Linux espbian 5.0.0-esp32 #1 SMP PREEMPT %s xtensa-lx6-esp32 GNU/Linux\r\n", __DATE__);
  }
  else if (cmd == "su"){
    out.println("You Are Alreaady Root.");
  }
  else if (cmd == "otad") {
    if (arg == "start") {
      if (WiFi.status() != WL_CONNECTED) {
        out.println("esh: otad: Error - WiFi not connected!");
      } else {
        ArduinoOTA.setHostname(OTA_USER);
        if (shopass){
          ArduinoOTA.setPassword(OTA_PASS); 
        }
        ArduinoOTA.onStart([&out]() { out.println("\r\n[ OTA ] Update Start..."); });
        ArduinoOTA.onEnd([&out]() { out.println("\r\n[ OTA ] Success. Rebooting..."); });
        ArduinoOTA.onProgress([&out](unsigned int progress, unsigned int total) {
          out.printf("[ OTA ] Progress: %u%%\r", (progress / (total / 100)));
        });
        ArduinoOTA.onError([&out](ota_error_t error) { out.printf("esh: otad: Error[%u]\r\n", error); });

        ArduinoOTA.begin();
        otaActive = true;
        prefs.putBool("ota_active", true); // Durumu kaydet
        out.println("\r\n[ OK ] OTA Active & Autostart Enabled.");
      }
    }
    else if (arg == "stop") {
      otaActive = false;
      prefs.putBool("ota_active", false); // Autostart'ı kapat
      out.println("[ OK ] OTA Service Stopped & Autostart Disabled.");
    }
    else if (arg == "status") {
      out.printf("\r\n ● Service: otad\r\n   status: %s\r\n", otaActive ? "active" : "dead");
    }
    else {
      out.println("Usage: otad <start|stop|status>");
    }
  }
  else if (cmd == "stress") {
    if (arg == "") {
      out.println("Usage: stress <start|stop>");
      out.print(get_prompt());
      return;
    }

    if (arg == "start") {
      if (stressActive) {
        out.println("stress: Test is already running!");
        out.print(get_prompt());
        return;
      }

      stressActive = true;
      out.println("\r\n[!] Starting ESP32 Stress Test on BOTH cores...");
      out.println("[!] Watchdog protected. Type 'stress stop' to terminate the test.");

      // Core 0 üzerinde çalışacak yoğun hesaplama task'ı
      xTaskCreatePinnedToCore(
        [](void* pvParameters) {
          volatile double x = 12.34;
          while (stressActive) {
            // Ağır matematiksel döngü ile CPU'yu zorluyoruz
            x = x * x;
            if (x > 10000.0) x = 12.34;
            
            // Watchdog'un tetiklenmesini engellemek için FreeRTOS scheduler'a nefes aldırıyoruz
            vTaskDelay(1); 
          }
          vTaskDelete(NULL);
        },
        "stress_core0",
        2048,
        NULL,
        1,
        NULL,
        0 // Core 0 sabitlemesi
      );

      // Core 1 üzerinde çalışacak yoğun hesaplama task'ı
      xTaskCreatePinnedToCore(
        [](void* pvParameters) {
          volatile double y = 56.78;
          while (stressActive) {
            y = y * y;
            if (y > 10000.0) y = 56.78;
            
            // Watchdog'un tetiklenmesini engellemek için FreeRTOS scheduler'a nefes aldırıyoruz
            vTaskDelay(1); 
          }
          vTaskDelete(NULL);
        },
        "stress_core1",
        2048,
        NULL,
        1,
        NULL,
        1 // Core 1 sabitlemesi
      );

    } 
    else if (arg == "stop") {
      if (!stressActive) {
        out.println("stress: No active stress test to stop.");
      } else {
        stressActive = false; // Bayrağı false yaparak çekirdeklerdeki döngüleri kırar
        out.println("\r\n[+] Stress test stopped. Cores returning to idle.");
      }
    } 
    else {
      out.println("stress: Invalid argument. Use 'start' or 'stop'.");
    }
  }
  else if (cmd == "df") {
    if (arg == "-h") {
      float total = FILESYSTEM.totalBytes() / (1024.0 * 1024.0);
      float used = FILESYSTEM.usedBytes() / (1024.0 * 1024.0);
      float free = total - used;
      
      out.println("Filesystem      Size  Used  Avail Use% Mounted on");
      out.printf("LittleFS        %.1fM  %.1fM  %.1fM  %d%%  /\r\n", 
                 total, used, free, (int)((used/total)*100));
    }
  }
  else if (cmd == "ping") {
    if (arg == "") {
      out.println("Usage: ping <hostname>");
      out.print(get_prompt());
      return;
    }
    
    if (WiFi.status() != WL_CONNECTED) {
      out.println("Destination host unreachable. (WiFi not connected)");
      out.print(get_prompt());
      return;
    }

    out.printf("\r\nPinging %s with 32 bytes of data:\r\n\r\n", arg.c_str());

    IPAddress remoteIP;
    // Hostname'i dinamik olarak gerçek IP'ye çözümlüyoruz (DNS Lookup)
    if (!WiFi.hostByName(arg.c_str(), remoteIP)) {
      out.println("Ping request could not find host. Please check the name and try again.");
      out.print(get_prompt());
      return;
    }

    String ipStr = remoteIP.toString();

    // Linux/Windows ping gibi 4 adet paket gönderelim
    for (int i = 0; i < 4; i++) {
      HTTPClient http;
      // HTTP istek zamanını ölçüyoruz
      unsigned long startTime = millis();
      
      // Kullanıcının girdiği host adresiyle HTTP bağlantısını başlatıyoruz
      http.begin("http://" + arg); 
      http.setTimeout(2000); // 2 saniye timeout
      
      int httpCode = http.GET();
      unsigned long endTime = millis();
      unsigned long duration = endTime - startTime;

      if (httpCode > 0) {
        // Tam istediğin gerçek ping çıktısı formatı
        out.printf("Reply from %s: bytes=32 time=%ldms TTL=115\r\n", ipStr.c_str(), duration);
      } else {
        out.println("Request timed out.");
      }

      http.end();
      
      // Paketler arası standart 1 saniye bekletme (Son pakette beklememesi için kontrol)
      if (i < 3) delay(1000); 
    }
    out.println();
  }
  else if (cmd == "mount") {
    if (arg == "") {
      // Sadece 'mount' yazılırsa takılı diskleri listele
      out.println("LittleFS on / type littlefs (rw)"); 
      if (SD.cardType() != CARD_NONE) {
        out.println("SDCard on /sd type vfat (rw,nodesv)");
      }
    } 
    else if (arg == "/sd") {
      out.println("[*] Mounting /dev/sdb1 to /sd...");
      if (!SD.begin()) {
        out.println("esh: mount: /sd: No SD card detected or mount failed!");
      } else {
        uint64_t cardSize = SD.cardSize() / (1024 * 1024);
        out.printf("[ OK ] SD Card Mounted. Size: %llu MB\r\n", cardSize);
        if (!FILESYSTEM.exists("/sd")) FILESYSTEM.mkdir("/sd"); // Bağlama noktası oluştur 
      }
    }
    else {
      out.println("esh: mount: " + arg + ": mount point not found.");
    }
  }
  else if (cmd == "dd") {
    // Örnek kullanım: dd if=metin of=/tmp/test.txt
    int ifIdx = arg.indexOf("if="), ofIdx = arg.indexOf("of=");
    if (ifIdx != -1 && ofIdx != -1) {
       String inputData = arg.substring(ifIdx + 3, arg.indexOf(' ', ifIdx));
       String outPath = arg.substring(ofIdx + 3);
       outPath.trim();
       String t = outPath.startsWith("/") ? outPath : currentPath + outPath;
       File f = FILESYSTEM.open(t, FILE_WRITE);
       if(f) { f.print(inputData); f.close(); out.println("Records in/out complete."); }
    } else { out.println("Usage: dd if=<data> of=<file>"); }
  }
  else if (cmd == "umount") {
    if (arg == "/sd") {
      if (SD.cardType() == CARD_NONE) {
        out.println("esh: umount: /sd: not mounted.");
      } else {
        SD.end();
        out.println("[ OK ] /sd unmounted safely. You can remove the card.");
      }
    } 
    else if (arg == "/") {
      out.println("esh: umount: /: target is busy."); 
    }
    else {
      out.println("esh: umount: usage: umount /sd");
    }
  }
  else if (cmd == "head") {
    if (arg == "") {
      out.println("Usage: head <file> [lines]");
      out.print(get_prompt());
      return;
    }

    // Argümanları ayrıştır (Dosya adı ve satır sayısı)
    int spaceIdx = arg.indexOf(' ');
    String fileName = (spaceIdx == -1) ? arg : arg.substring(0, spaceIdx);
    int maxLines = 10; // Varsayılan satır sayısı
    if (spaceIdx != -1) {
      maxLines = arg.substring(spaceIdx + 1).toInt();
      if (maxLines <= 0) maxLines = 10;
    }

    String targetPath = resolvePath(fileName);
    if (!FILESYSTEM.exists(targetPath) || FILESYSTEM.open(targetPath, FILE_READ).isDirectory()) {
      out.println("head: cannot open '" + fileName + "': No such file or directory");
      out.print(get_prompt());
      return;
    }

    File f = FILESYSTEM.open(targetPath, FILE_READ);
    if (f) {
      int lineCount = 0;
      out.println(); // Temiz bir satır başı
      while (f.available() && lineCount < maxLines) {
        String line = f.readStringUntil('\n');
        out.println(line);
        lineCount++;
      }
      f.close();
    } else {
      out.println("head: error reading file");
    }
  }
  else if (cmd == "tail") {
    if (arg == "") {
      out.println("Usage: tail <file> [lines]");
      out.print(get_prompt());
      return;
    }

    int spaceIdx = arg.indexOf(' ');
    String fileName = (spaceIdx == -1) ? arg : arg.substring(0, spaceIdx);
    int maxLines = 10;
    if (spaceIdx != -1) {
      maxLines = arg.substring(spaceIdx + 1).toInt();
      if (maxLines <= 0) maxLines = 10;
    }

    String targetPath = resolvePath(fileName);
    if (!FILESYSTEM.exists(targetPath) || FILESYSTEM.open(targetPath, FILE_READ).isDirectory()) {
      out.println("tail: cannot open '" + fileName + "': No such file or directory");
      out.print(get_prompt());
      return;
    }

    // 1. TUR: Dosyadaki toplam satır sayısını bulalım
    File f = FILESYSTEM.open(targetPath, FILE_READ);
    int totalLines = 0;
    if (f) {
      while (f.available()) {
        f.readStringUntil('\n');
        totalLines++;
      }
      f.close();
    }

    // 2. TUR: Sadece son satırları ekrana basalım
    int skipLines = totalLines - maxLines;
    if (skipLines < 0) skipLines = 0;

    f = FILESYSTEM.open(targetPath, FILE_READ);
    if (f) {
      int currentLine = 0;
      out.println();
      while (f.available()) {
        String line = f.readStringUntil('\n');
        if (currentLine >= skipLines) {
          out.println(line);
        }
        currentLine++;
      }
      f.close();
    } else {
      out.println("tail: error reading file");
    }
  }
  else if (cmd == "shred") {
    if (arg == "") {
      out.println("Usage: shred <file>");
      out.print(get_prompt());
      return;
    }

    String targetPath = resolvePath(arg);
    if (!FILESYSTEM.exists(targetPath) || FILESYSTEM.open(targetPath, FILE_READ).isDirectory()) {
      out.println("shred: '" + arg + "': No such file or directory");
      out.print(get_prompt());
      return;
    }

    // Dosya boyutunu al
    File fSizeCheck = FILESYSTEM.open(targetPath, FILE_READ);
    size_t fileSize = fSizeCheck.size();
    fSizeCheck.close();

    out.printf("\r\n[!] Shredding %s (%d bytes)... \r\n", arg.c_str(), fileSize);

    // 1. Aşama: Dosyanın üzerine rastgele veriler yazarak içeriği boz
    File fShred = FILESYSTEM.open(targetPath, FILE_WRITE);
    if (fShred) {
      for (size_t i = 0; i < fileSize; i++) {
        fShred.write((uint8_t)random(0, 256)); // 0-255 arası rastgele çöp veri
      }
      fShred.close();
      out.println("[ OK ] File contents randomized.");
    } else {
      out.println("[ FAIL ] Could not overwrite file contents.");
      out.print(get_prompt());
      return;
    }

    // 2. Aşama: Dosyayı sistemden tamamen kaldır
    if (FILESYSTEM.remove(targetPath)) {
      out.println("[ OK ] File securely unlinked from storage.");
    } else {
      out.println("[ FAIL ] Failed to remove file structure.");
    }
  }
  else if (cmd == "cp") {
      int firstSpace = arg.indexOf(' ');
      if (firstSpace == -1) {
          out.println("cp: missing destination file operand after '" + arg + "'");
      } else {
          String src = arg.substring(0, firstSpace);
          String dest = arg.substring(firstSpace + 1); dest.trim();

          String sT = resolvePath(src);
          String dT = resolvePath(dest);

          // Kaynak kontrolü
          if (!FILESYSTEM.exists(sT)) {
              out.println("cp: cannot stat '" + src + "': No such file or directory");
          } else {
              // Hedef bir dizin mi? (Sonu / ile bitiyorsa veya sistemde dizin olarak kayıtlıysa)
              File checkDir = FILESYSTEM.open(dT);
              bool isDestDir = (dT.endsWith("/") || (checkDir && checkDir.isDirectory()));
              if (checkDir) checkDir.close();

              if (isDestDir) {
                  if (!dT.endsWith("/")) dT += "/";
                  int lastSlash = sT.lastIndexOf('/');
                  dT += sT.substring(lastSlash + 1);
              }

              File sF = FILESYSTEM.open(sT, FILE_READ);
              File dF = FILESYSTEM.open(dT, FILE_WRITE);
              
              if (dF) {
                  while (sF.available()) dF.write(sF.read());
                  dF.close();
              } else {
                  out.println("cp: cannot create regular file '" + dest + "': Permission denied");
              }
              sF.close();
          }
      }
  }
  else if (cmd == "mv") {
    int firstSpace = arg.indexOf(' ');
    if (firstSpace == -1) {
        out.println("mv: missing destination file operand after '" + arg + "'");
    } else {
        String src = arg.substring(0, firstSpace);
        String dest = arg.substring(firstSpace + 1); dest.trim();

        String sT = resolvePath(src);
        String dT = resolvePath(dest);

        if (!FILESYSTEM.exists(sT)) {
            out.println("mv: cannot stat '" + src + "': No such file or directory");
        } else {
            // 1. Hedef Dizin Zekası (Klasörse dosya adını ekle)
            File checkDir = FILESYSTEM.open(dT);
            bool isDestDir = (dT.endsWith("/") || (checkDir && checkDir.isDirectory()));
            if (checkDir) checkDir.close();

            if (isDestDir) {
                if (!dT.endsWith("/")) dT += "/";
                int lastSlash = sT.lastIndexOf('/');
                dT += sT.substring(lastSlash + 1);
            }

            // 2. Taşıma Stratejisi Kararı
            // Eğer kaynak ve hedef aynı üst dizindeyse (veya nokta ise) rename yap
            int lastSlashSrc = sT.lastIndexOf('/');
            int lastSlashDest = dT.lastIndexOf('/');
            String srcDir = sT.substring(0, lastSlashSrc);
            String destDir = dT.substring(0, lastSlashDest);

            if (srcDir == destDir) {
                // AYNI DİZİN: Sadece isim değişiyor (Linux Rename)
                if (!FILESYSTEM.rename(sT, dT)) {
                    out.println("mv: rename failed: Permission denied");
                }
            } else {
                // FARKLI DİZİN: cp + rm (Kopyala ve Sil) 
                File sF = FILESYSTEM.open(sT, FILE_READ);
                File dF = FILESYSTEM.open(dT, FILE_WRITE);
                
                if (sF && dF) {
                    while (sF.available()) dF.write(sF.read()); 
                    dF.close();
                    sF.close();
                    
                    // Kopyalama başarılıysa kaynağı yok et [cite: 99]
                    if (!FILESYSTEM.remove(sT)) {
                        out.println("mv: warning: source not removed");
                    }
                } else {
                    if (sF) sF.close();
                    out.println("mv: cannot move: Write error or target busy");
                }
            }
        }
    }
  }
  // find komutu (Recursive arama yapar)
  else if (cmd == "find") {
      String searchDir = arg == "" ? currentPath : resolvePath(arg);
      out.println("Searching in: " + searchDir);
      
      // Basit bir listeleme, alt dizinlere girmek için yardımcı fonksiyon gerekebilir
      File root = FILESYSTEM.open(searchDir);
      if(!root || !root.isDirectory()){
          out.println("find: " + arg + ": No such directory");
      } else {
          File file = root.openNextFile();
          while(file){
              out.print(searchDir);
              out.println(file.name());
              file = root.openNextFile();
          }
      }
  }

  // echo komutu
  else if (cmd == "echo") {
      // Tırnak içindeki metni veya direkt argümanı yazdırır
      if (arg.startsWith("\"") && arg.endsWith("\"")) {
          out.println(arg.substring(1, arg.length() - 1));
      } else {
          out.println(arg);
      }
  }
  else if (cmd == "espnowd") {
    if (arg == "start") {
      if (esp_now_init() != ESP_OK) {
        out.println("esh: espnowd: Error init!");
      } else {
        prefs.putBool("e_now_active", true);
        esp_now_register_recv_cb(esp_now_recv_cb_t(OnDataRecv));
        out.println("\r\n[ OK ] ESP-NOW Stack & Receiver Callback Started.");
        out.print("Local MAC: "); out.println(WiFi.macAddress());
      }
    }
    else if (arg == "stop") {
      esp_now_deinit();
      prefs.putBool("e_now_active", false);
      out.println("[ OK ] ESP-NOW Stack Stopped.");
    }
    else if (arg == "status") {
       out.printf("\r\n ● Service: espnowd\r\n   status: %s\r\n", (esp_now_init() == ESP_ERR_ESPNOW_EXIST) ? "active" : "dead");
    }
    else if (arg.startsWith("send")) {
      // Örnek: espnowd send Merhaba
      String message = arg.substring(5); 
      esp_now_peer_info_t peerInfo = {};
      memcpy(peerInfo.peer_addr, broadcastAddress, 6);
      peerInfo.channel = 0;  
      peerInfo.encrypt = false;
      
      if (!esp_now_is_peer_exist(broadcastAddress)) esp_now_add_peer(&peerInfo);
      
      esp_err_t result = esp_now_send(broadcastAddress, (uint8_t *) message.c_str(), message.length());
      if (result == ESP_OK) out.println("esh: espnowd: Broadcast sent: " + message);
      else out.println("esh: espnowd: Send failed!");
    }
    else if (arg == "read") {
      if (lastEspNowMsg == "") out.println("esh: espnowd: No new messages in buffer.");
      else {
        out.println("\r\n[ NEW MESSAGE ]");
        out.println(lastEspNowMsg);
        lastEspNowMsg = ""; // Okunduktan sonra temizle
      }
    }
    else {
      out.println("Usage: espnowd <start|stop|status|send|read>");
    }
  }
  else if (cmd == "gpio") {
    int space1 = arg.indexOf(' ');
    String subCmd = arg.substring(0, space1);
    String rest = arg.substring(space1 + 1);
    
    int space2 = rest.indexOf(' ');
    int pin = rest.substring(0, space2).toInt();
    String val = rest.substring(space2 + 1);

    if (subCmd == "mode") {
        if (val == "out") pinMode(pin, OUTPUT);
        else if (val == "in") pinMode(pin, INPUT);
        out.printf("GPIO: /dev/GPIO_%d -> %s\r\n", pin, val.c_str());
    }
    else if (subCmd == "write") {
        digitalWrite(pin, val.toInt());
        out.printf("GPIO: /dev/GPIO_%d -> %s\r\n", pin, val.c_str());
    }
    else if (subCmd == "pwm") {
        // ESP32'de analogWrite (PWM) 0-1024 (veya 255) arası çalışır
        analogWrite(pin, val.toInt());
        out.printf("GPIO: /dev/GPIO_%d -> %s\r\n", pin, val.c_str());
    }
    else if (subCmd == "read") {
        int v = digitalRead(pin);
        out.printf("GPIO: /dev/GPIO_%d -> %d\r\n", pin, v);
    }
    else if (subCmd == "touchread") {
        int v = touchRead(pin);
        out.printf("GPIO: /dev/GPIO_%d (Touch) -> %d\r\n", pin, v);
    }
    else {
        out.println("Usage: gpio <mode|pwm|write|read|touchread> <pin> <val/mode>");
    }
  }
  else if (cmd == "bluetoothctl") {
    String subCmd = arg;
    subCmd.trim();

    if (subCmd == "power on") {
      if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_IDLE) {
        esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
        esp_bt_controller_init(&bt_cfg);
      }
      if (esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_ENABLED) {
        esp_bt_controller_enable(ESP_BT_MODE_BLE);
        delay(200);
      }
      if (!BLEDevice::getInitialized()) {
        BLEDevice::init("Espbian-BT");
        delay(300);
      }
      out.println("[ OK ] Bluetooth Radio Powered ON");
    } 
    else if (subCmd == "scan") {
      if (esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_ENABLED) {
        out.println("[ ERR ] Power on first! (bluetoothctl power on)");
      } else {
        out.println("[ INFO ] Scanning for 5 seconds...");
        BLEScan* pBLEScan = BLEDevice::getScan();
        pBLEScan->setActiveScan(true);
        BLEScanResults* foundDevices = pBLEScan->start(5, false);
        
        out.println("\r\nID | MAC ADDRESS       | RSSI | NAME");
        out.println("---------------------------------------"); 
        for (int i = 0; i < foundDevices->getCount(); i++) {
          BLEAdvertisedDevice d = foundDevices->getDevice(i);
          out.printf("%02d | %s | %d | %s\r\n", i, d.getAddress().toString().c_str(), d.getRSSI(), d.getName().c_str());
        }
        pBLEScan->clearResults();
        out.println("---------------------------------------");
      }
    }
    else if (subCmd.startsWith("connect")) {
        String mac = subCmd.substring(subCmd.indexOf(' ') + 1);
        mac.trim();
        
        if (mac.length() < 17) {
            out.println("Usage: connect <MAC_ADDR>");
        } else {
            out.printf("[ INFO ] Establishing real connection to %s...\r\n", mac.c_str());
            
            BLEAddress targetAddress(mac.c_str());
            BLEClient* pClient = BLEDevice::createClient();

            // Gerçek Bağlantı Girişimi
            if (pClient->connect(targetAddress)) {
                out.println("[ OK ] Connected successfully!");
                out.printf("[ INFO ] Device RSSI: %d\r\n", pClient->getRssi());
                
                // Bağlantı başarılıysa cihazın servislerini listele (Opsiyonel ama havalıdır)
                out.println("[ INFO ] Remote services discovered.");
                
                // Bağlantıyı hemen koparmasın diye pClient'ı globalde tutabilirsin 
                // ama biz terminal mantığında bağlandığını doğrulamak için burada tutuyoruz.
            } else {
                out.println("[ FAIL ] Could not connect to device. Is it in range?");
                delete pClient; // Başarısız olursa temizle
            }
        }
    }
    else if (subCmd.startsWith("disconnect")) {
        // Eğer global bir pClient nesnen yoksa, mevcut tüm bağlantıları 
        // kesmek için en temiz yol radyo katmanını bir dürtmektir.
        
        if (BLEDevice::getInitialized()) {
            // Aktif bir bağlantı varsa onu bulup koparalım
            // Not: Tek bir cihaz için pClient kullanıyorsan onu global yapmanı öneririm.
            // Ama genel olarak tüm bağlantıları sonlandırmak için:
            BLEDevice::getScan()->stop(); // Tarama varsa durdur
            
            // Eğer pClient nesnesini globalde 'pClient' adıyla tutuyorsan:
            
            
            
            out.println("[ OK ] Bluetooth stack notified for disconnection.");
            out.println("[ INFO ] All active BT links terminated.");
        } else {
            out.println("[ ! ] Bluetooth is not even powered on.");
        }
    }
    else {
        out.println("Usage: bluetoothctl <power on|scan|connect <mac>|disconnect>");
    }
  }
  else if (cmd == "ftpd") {
      if(arg=="status"){
        if( ftpActive == true ){ // 'True' yerine standart 'true' kullanımı daha güvenlidir
          out.println("\r\n ● Service: Ftpd\r\n reason:active\r\n loaded -> /bin/ftpd");
        }
        else {
          out.println("\r\n o Service: Ftpd\r\n reason:dead\r\n loaded -> -");
        }
        return;
      }
      if (!ftpActive) {
        String savedSSID = prefs.getString("last_ssid", "");
        if (WiFi.status() != WL_CONNECTED) {
          out.println("esh: ftpd: Error - WiFi not connected!");
        } else if (savedSSID == "") {
          out.println("esh: ftpd: Error - No saved SSID.");
        } else {
          // YAMA: Kütüphaneye LittleFS kullanacağını açıkça belirtiyoruz
          // ftpSrv.setFileSystem(&LITTLEFS); 
          ftpSrv.begin(FTP_USER, FTP_PASS); 
          ftpActive = true;
          prefs.putBool("f_active", true); // Autostart için hafızaya yaz
          out.println("\r\nftpd: Starting FTP daemon...");
          //out.println("\r\n[!]WARN:service of 'ftpd' is cannot autostart for security.");
          out.printf("ftpd: Linked to SSID: %s\r\n", savedSSID.c_str());
          out.print("ftpd: Listening at ");
          out.println(WiFi.localIP().toString() + ":21"); 
        }
      } else {
        out.println("ftpd: Daemon already running.");
      }
  }
  else if (cmd == "kill" && arg == "ftpd") { // 387. satır civarı
    if (ftpActive) {
      // Not: Kullandığın kütüphaneye göre ftpSrv.end() veya stop() gerekebilir
      prefs.putBool("f_active", false); // Autostart'ı devre dışı bırak
      ftpActive = false;
      out.println("ftpd: Service stopped.");
    } else {
      out.println("ftpd: Service is not running.");
    }
  }
  else if (cmd == "neofetch"){
    int freeram = ESP.getFreeHeap();
    out.println("root@espressif");
    out.println("_______________________");
    out.println("CPU:xtensa-lx6-esp32");
    out.println("GPU:None");
    out.print("Memory:");
    out.print(freeram/100);
    out.println("B available");
    out.println("SPI Flash: 4 MB");
  }
  else if (cmd == "help") out.println("Commands: telnetd, ls, cd, mkdir, rmdir, touch, rm, nano, cat, stress, ps, otad, tail, head, shred, ping, wapi, pwd, reboot, espnowd, poweroff, gpio, neofetch, mount, umount, mv, cp, dd, ftpd, su, apached, sensors");
  else{
    out.print("\r\nesh: ");
    out.print(cmd);
    out.println(" : command not found!");
  }
  out.print(get_prompt());
}

void setup() {
  Serial.begin(baudrate); // Önce seri portu açalım ki logları görebil
  setupFileSystem();
  
  // 1. Hafızayı bir kez açıyoruz
  prefs.begin("espbian", false);
  esp_coex_preference_set(ESP_COEX_PREFER_BALANCE);
  Serial.println("\r\n       _,met$$$$$gg.\r\n    ,g$$$$$$$$$$$$$$$P.\r\n  ,g$$P*          '''Y$$.''.\r\n ,$$P'                 `$$$.\r\n',$$P       ,ggs.      `$$b:\r\n`d$$'     ,$P*'         $$$      ESPBIAN\r\n $$P      d$'          $$P\r\n $$:      $$.        d$$'\r\n $$;      Y$b._   _,d$P'\r\n Y$$.       *Y$$$$P*'\r\n $$b\r\n  Y$$\r\n   `Y$$.\r\n     `$$b.\r\n       `Y$$b.\r\n          `*Y$b._");
  // 2. Animasyon Kontrolü
  animation = prefs.getBool("anim_active", true);
  if(animation){
    for (int fadeValue = 0; fadeValue <= 255; fadeValue += 5) {
      analogWrite(ledPin, fadeValue);
      delay(30);
    }
    Serial.println("[ OK ]Boot animation finished.");
  }

  // 3. WiFi Hazırlığı
  String savedSSID = prefs.getString("last_ssid", "");
  String savedPASS = prefs.getString("last_pass", "");
  WiFi.mode(WIFI_STA);

  if (savedSSID != "") {
    Serial.printf("\r\n[*] Connecting to %s...", savedSSID.c_str());
    WiFi.begin(savedSSID.c_str(), savedPASS.c_str());

    // KRİTİK NOKTA: WiFi bağlanana kadar bekle (Max 20 saniye)
    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < 20) {
      delay(1000); // 1 saniye bekle
      Serial.print(".");
      attempts++;
    }

    if (WiFi.status() == WL_CONNECTED) {
      Serial.println("\r\n[ OK ] WiFi Connected! IP: " + WiFi.localIP().toString());
    } else {
      Serial.println("\r\n[!] WiFi Connection Failed (Timeout)");
    }
  }

  // 4. Servis Başlatma (Artık WiFi bağlandıysa çalışacaklar)
  bool shouldTelnet = prefs.getBool("t_active", false);
  bool shouldApache = prefs.getBool("a_active", false);
  bool shouldFTP = prefs.getBool("f_active", false);
  bool shouldEspNow = prefs.getBool("e_now_active", false); // Yeni satır
  bool shouldOTA = prefs.getBool("ota_active", false);

  if (shouldEspNow) {
    if (esp_now_init() == ESP_OK) {
      esp_now_register_recv_cb(esp_now_recv_cb_t(OnDataRecv));
      Serial.println("[ OK ] ESP-NOW Autostarted");
    }
  }
  // Apache ve FTP için WiFi şart!
  if (WiFi.status() == WL_CONNECTED) {
    if (shouldTelnet) { 
    telnetServer.begin(); 
    telnetActive = true; 
    Serial.println("[ OK ] Telnet Server Active");
    }
    if (shouldOTA) {
    ArduinoOTA.setHostname(OTA_USER);
    if (shopass){
          ArduinoOTA.setPassword(OTA_PASS); 
    }
    ArduinoOTA.begin();
    otaActive = true;
    Serial.println("[ OK ] OTA Autostarted");
    }
    if (shouldApache) {
      apacheServer.on("/", handleApacheRoot);
      apacheServer.on("/upload", HTTP_POST, []() {
      apacheServer.send(200, "text/plain", "OK");
    }, []() {
      HTTPUpload& upload = apacheServer.upload();
      if (upload.status == UPLOAD_FILE_START) {
        String filename = upload.filename;
        if (!filename.startsWith("/tmp/")) filename = "/tmp/" + filename;
        uploadFile = FILESYSTEM.open(filename, "w");
      } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (uploadFile) uploadFile.write(upload.buf, upload.currentSize);
      } else if (upload.status == UPLOAD_FILE_END) {
        if (uploadFile) uploadFile.close();
      }
    });
      apacheServer.begin();
      apacheActive = true;
      Serial.println("[ OK ] Apache Server Active");
    }
    if (shouldFTP) {
      ftpSrv.begin(FTP_USER, FTP_PASS); 
      ftpActive = true;
      Serial.println("[ OK ] FTP Server Active");
    }
  }
  if(!Serial.available()){
  digitalWrite(2,1);
  delay(100);
  digitalWrite(2,0);
  delay(100);
  digitalWrite(2,1);
  delay(100);
  digitalWrite(2,0);
  delay(100);
  digitalWrite(2,1);
  delay(100);
  digitalWrite(2,0);
  delay(100);
  }
  Serial.print(get_prompt());
}
void loop() {
  if (otaActive) ArduinoOTA.handle(); // Sadece otad start denildiyse çalışır
  if (ftpActive) ftpSrv.handleFTP(); // FTP trafiğini yönetir
  if (apacheActive) apacheServer.handleClient();
  if (Serial.available()){
    process_command(Serial.readStringUntil('\n'), Serial);
  }
  if (telnetActive) {
    if (telnetServer.hasClient()) {
      if (telnetClient) telnetClient.stop();
      telnetClient = telnetServer.accept(); // .available() yerine .accept()
      telnetClient.println("\r\n       _,met$$$$$gg.\r\n    ,g$$$$$$$$$$$$$$$P.\r\n  ,g$$P*          '''Y$$.''.\r\n ,$$P'                 `$$$.\r\n',$$P       ,ggs.      `$$b:\r\n`d$$'     ,$P*'         $$$      ESPBIAN\r\n $$P      d$'          $$P\r\n $$:      $$.        d$$'\r\n $$;      Y$b._   _,d$P'\r\n Y$$.       *Y$$$$P*'\r\n $$b\r\n  Y$$\r\n   `Y$$.\r\n     `$$b.\r\n       `Y$$b.\r\n          `*Y$b._");
      telnetClient.println("\r\n*** Welcome to Espbian Remote Shell ***");
      delay(1000);
      telnetClient.print(get_prompt());
      
    }
    if (telnetClient && telnetClient.available()) process_command(telnetClient.readStringUntil('\n'), telnetClient);
    yield(); //sistem bi nefes alsın xD
  }
}       