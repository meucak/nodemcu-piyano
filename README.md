# NodeMCU Piyano (S25 Edition)

ESP8266 NodeMCU için sıfır harici bağımlılıklı, gzip sıkıştırmalı `PROGMEM` web paneli ve interaktif demo paketi.

Arayüz **S25 Piyano** tasarım dilindedir: mat antrasit şasi (`#1E1E21`), kehribar durum LED'i (`#E59A24`), `3px` kızıl keçe ayraç (`#7D2222`) ve dokunsal fildişi/abanoz tuşlar. **42.7 KB** HTML, ESP8266 üzerinden **12.5 KB gzip** olarak servis edilir.

> **Mavi LED Kuralı:** NodeMCU üzerindeki dahili mavi LED (`GPIO2`, active-LOW) açılışta, Wi-Fi bağlantısında ve boşta **kapalıdır**. Yalnızca kullanıcı elle açtığında, `2x Test`, `Mors` veya `LED Senk` etkinleştirildiğinde yanar ve işlem bitince otomatik kapanır.

## Özellikler

- **Piyano:** 2 oktav Web Audio synth (`Piyano`, `Sıcak Org`, `FM Zil`, `Synth Kare`), oktav `−/+` (`Z`/`X`), `Sustain` (`Space`), `Etiket`, isteğe bağlı `LED Senk`, klavye/fare sürükleme/çoklu dokunma ve 32 notaya kadar kayıt + NodeMCU RAM üzerinden cihazlar arası paylaşım.
- **Mors:** Türkçe karakter destekli non-blocking donanım Mors LED vericisi + ekran/ses senkronu (`6–24 WPM`).
- **Refleks:** Reaksiyon süresi mini oyunu; ekran, `Space` veya kart üzerindeki fiziksel `FLASH` (`GPIO0`) tuşu ile oynanır. Ortak kart rekoru ve son 5 tur geçmişi.
- **Ağ / Sistem:** Chip ID, MAC, IP, GW/DNS, RSSI, Heap/fragmantasyon, uptime, reset nedeni, canlı **Wi-Fi tarayıcı** (`RSSI` sıralı), dış HTTP internet testi (`api.ipify.org`), seri port mesaj köprüsü ve onaylı yeniden başlatma.

## Kurulum & Yükleme (`arduino-cli`)

1. Wi-Fi ayar dosyasını oluşturun:
   ```bash
   cp nodemcu_web_demo/secrets.example.h nodemcu_web_demo/secrets.h
   ```
   `nodemcu_web_demo/secrets.h` içine kendi `WIFI_SSID`, `WIFI_PASS` ve `HOSTNAME` değerlerinizi yazın.

2. `index.html` dosyasında değişiklik yaparsanız gzip header'ı yeniden üretin:
   ```bash
   python3 build_html.py
   ```

3. Derleyip yükleyin:
   ```bash
   arduino-cli compile --fqbn esp8266:esp8266:nodemcuv2 nodemcu_web_demo
   arduino-cli upload -p /dev/ttyUSB0 --fqbn esp8266:esp8266:nodemcuv2 nodemcu_web_demo
   ```

4. Aynı ağdan açın: `http://nodemcu.local` veya seri monitörde yazan IP adresi.

## HTTP API

| Uç | Açıklama |
| :--- | :--- |
| `GET /` | S25 Piyano arayüzü (`Content-Encoding: gzip`, `PROGMEM`) |
| `GET /api/status` | Telemetri, LED, Mors, refleks rekoru ve son olay günlüğü (JSON) |
| `POST /api/led?state=on\|off\|toggle\|pulse` | Dahili mavi LED kontrolü |
| `POST /api/morse?text=...&wpm=12` | Non-blocking Mors LED gönderimi (`stop=1` ile durdurma) |
| `GET/POST /api/melody` | Ortak 32 notalık melodi okuma/kaydetme (`data=midi:t:d,...`) |
| `GET/POST /api/score` | Refleks skoru gönderme (`ms=...`) ve sıfırlama (`reset=1`) |
| `GET /api/scan` | Etraftaki Wi-Fi ağlarını RSSI sıralı tarar (en güçlü 12 ağ) |
| `GET /api/inet` | `api.ipify.org` üzerinden dış internet erişim & gecikme testi |
| `POST /api/note?msg=...` | Seri port / olay günlüğüne mesaj gönderir |
| `POST /api/restart` | Kartı yeniden başlatır |

## Kaynak Yapısı

```text
nodemcu-piyano/
├── build_html.py
├── nodemcu_web_demo/
│   ├── nodemcu_web_demo.ino
│   ├── index.html
│   ├── index_html_gz.h
│   └── secrets.example.h
├── .gitignore
└── README.md
```
