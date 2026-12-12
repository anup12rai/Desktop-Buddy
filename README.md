# MEEK: Wi-Fi-configurable AI chatbot for ESP32-S3

```
meek-chatbot/
├── render.yaml                 Render deployment blueprint
├── backend/                    FastAPI server + web UI
│   ├── app.py                  API, auth, encrypted storage
│   ├── main.py                 local entry point
│   ├── requirements.txt
│   ├── .env.example
│   └── static/  index.html  style.css  app.js
└── firmware/                   PlatformIO project
    ├── platformio.ini
    ├── include/config.h        server URL + device token (edit once)
    └── src/
        main.cpp  Storage.h  WifiMgr.h  Portal.h  Cloud.h  Groq.h  Https.h
```

## How it works

```
Browser ──HTTPS──▶ Render server ◀──HTTPS (device polls every 3 s)── ESP32-S3 ──HTTPS──▶ Groq API
 (password login)   (encrypted store)   (device token)               (NVS flash)
```

* The ESP32 always connects **out**, so it works behind any router and you can manage it from anywhere.
* **First setup:** with no saved Wi-Fi, the ESP32 opens a hotspot `MEEK-Setup-XXXX` with a form.
  It tests the network before saving it. The same hotspot reopens if the device stays offline for 60 s.
* **Remote updates:** change Wi-Fi or the API key in the web UI. The device applies it, and if the new Wi-Fi
  cannot be joined it **rolls back** to the old one and reports the failure on the dashboard.
* **Chatbot** starts automatically once Wi-Fi is up, the clock is synced, and the key passes a live check.
  It stops (and says why) if the key is rejected or the limit is reached, then re-tests every 60 s.
  Chat from the web UI or from the Serial monitor.
* **Security:** the browser never receives the API key (it can only send one and sees the last 4 characters
  reported by the device). On the server, the key and Wi-Fi password are encrypted (Fernet). The UI needs an admin
  password (HttpOnly cookie, login rate limit); the device needs `DEVICE_TOKEN`. The device verifies TLS
  certificates for both the server and the AI API.

## Setup

### 1. Get a Groq API key
Create one at https://console.groq.com (free tier available). You will enter it in the web UI later.

### 2. Run the backend locally (optional test)
```bash
cd backend
python -m venv .venv && source .venv/bin/activate     # Windows: .venv\Scripts\activate
pip install -r requirements.txt
cp .env.example .env     # then edit the three values
python main.py           # http://localhost:8000
```
Generate secrets with: `python -c "import secrets; print(secrets.token_urlsafe(32))"`

### 3. Deploy to Render
1. Push this folder to a GitHub repo.
2. Render dashboard → **New → Blueprint** → select the repo (it reads `render.yaml`).
3. When asked, enter `ADMIN_PASSWORD` (a long passphrase). `DEVICE_TOKEN` and `SECRET_KEY` are generated.
4. After deploy, open the service → **Environment**, and copy `DEVICE_TOKEN`.
5. Your URL looks like `https://meek-control.onrender.com`.

Free plan note: saved settings are lost when the service restarts (the ESP32 keeps its own copy and keeps working;
just re-enter anything you want shown). For persistence use a paid plan with a disk (see comments in `render.yaml`).

### 4. Flash the firmware
1. Install VS Code + the **PlatformIO** extension (or `pip install platformio`).
2. Edit `firmware/include/config.h`: set `SERVER_URL` and `DEVICE_TOKEN`.
3. Connect the ESP32-S3. If you use the board's native **USB** port, uncomment the `build_flags` line in `platformio.ini`.
4. `cd firmware && pio run -t upload && pio device monitor`

### 5. Connect it
1. On your phone, join Wi-Fi `MEEK-Setup-XXXX` (password `meek-setup`, change it in `config.h`).
   The setup page opens automatically, or go to http://192.168.4.1
2. Enter your Wi-Fi name and password, then **Save and connect**.
3. Open your Render URL, sign in, and watch **Device → Wi-Fi** turn green.
4. Enter your Groq API key under **Update credentials → Send to device**. When **API key** and **Chatbot** turn green,
   chat in the web UI (or type in the Serial monitor).

### Everyday use
* Change Wi-Fi or the key any time from the web UI. No reflashing.
* Serial commands: `/portal` opens the setup hotspot, `/wipe` erases saved credentials.
* If the key hits its limit, the dashboard shows "Limit reached". Paste a new key and send.

## Hardening (recommended for real deployments)
* Enable ESP32 **flash encryption** and **NVS encryption** so credentials can't be read from the chip.
* Change `AP_PASSWORD`; use a long `ADMIN_PASSWORD`.
* The firmware pulls from `SERVER_URL` only over HTTPS and checks certificates; keep it that way.

## Extending
* **Another AI provider:** edit the two URLs and `GROQ_MODEL` in `Groq.h`/`config.h` (any OpenAI-compatible API).
* **Voice, display, sensors:** add modules in `firmware/src` and call them from `handleChat()` in `main.cpp`.
* **Several devices:** key `store.device` and the config by a device id in `app.py` and add an `X-Device-Id` header.

## Troubleshooting
| Symptom | Fix |
|---|---|
| Device stays "Offline" | Check `SERVER_URL` is `https://` with no trailing slash, and `DEVICE_TOKEN` matches. Watch Serial for `[cloud] sync failed`. Render's free tier may take ~50 s to wake. |
| `HTTP 401` in Serial | Token mismatch. |
| `ESP-TLS` / certificate errors | The clock isn't synced yet (needs internet NTP). Wait a few seconds. |
| Key shows "Key rejected" | Re-paste the key; make sure it is a Groq key. |
| Update "Failed" | The new Wi-Fi couldn't be joined (it is 2.4 GHz only on ESP32); the old network was restored. |
