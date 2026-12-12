"""MEEK backend: serves the web UI and the device API.

Security model
  * The browser never receives the AI API key. It can only send a new one, and sees a masked hint.
  * The key and Wi-Fi password are encrypted at rest (Fernet) and only ever returned to the
    device, over HTTPS, authenticated with DEVICE_TOKEN.
  * The web UI is protected by ADMIN_PASSWORD (signed HttpOnly session cookie, login rate-limit).
"""
import base64
import hashlib
import hmac
import json
import os
import threading
import time
import uuid
from collections import defaultdict, deque
from pathlib import Path
from typing import Optional

from cryptography.fernet import Fernet, InvalidToken
from dotenv import load_dotenv
from fastapi import Depends, FastAPI, Header, HTTPException, Request, Response
from fastapi.responses import FileResponse
from fastapi.staticfiles import StaticFiles
from itsdangerous import BadSignature, URLSafeTimedSerializer
from pydantic import BaseModel, Field

load_dotenv()

BASE = Path(__file__).parent
DATA_DIR = Path(os.getenv("DATA_DIR", BASE / "data"))
DATA_DIR.mkdir(parents=True, exist_ok=True)

ADMIN_PASSWORD = os.getenv("ADMIN_PASSWORD", "")
DEVICE_TOKEN = os.getenv("DEVICE_TOKEN", "")
SECRET_KEY = os.getenv("SECRET_KEY", "")
if not (ADMIN_PASSWORD and DEVICE_TOKEN and SECRET_KEY):
    raise RuntimeError("Set ADMIN_PASSWORD, DEVICE_TOKEN and SECRET_KEY (see .env.example).")

SESSION_TTL = 7 * 24 * 3600
OFFLINE_AFTER = 15          # seconds without a device sync => offline
CHAT_TIMEOUT = 90           # seconds to wait for the device to answer
MAX_IN_FLIGHT = 5

FERNET = Fernet(base64.urlsafe_b64encode(hashlib.sha256(("enc:" + SECRET_KEY).encode()).digest()))
signer = URLSafeTimedSerializer(SECRET_KEY, salt="session")


def enc(value: str) -> str:
    return FERNET.encrypt(value.encode()).decode()


def dec(token: Optional[str]) -> Optional[str]:
    if token is None:
        return None
    try:
        return FERNET.decrypt(token.encode()).decode()
    except InvalidToken:
        return None


class Store:
    """Tiny JSON store. Secrets inside are Fernet tokens. File mode 600."""

    def __init__(self, path: Path):
        self.path = path
        self.lock = threading.RLock()
        self.device: dict = {}  # last device report; memory only
        self.s = {"config": {"version": 0, "ssid": None, "password": None, "api_key": None},
                  "messages": []}
        if path.exists():
            try:
                self.s = json.loads(path.read_text())
            except Exception:
                pass

    def save(self):
        tmp = self.path.with_suffix(".tmp")
        tmp.write_text(json.dumps(self.s))
        os.chmod(tmp, 0o600)
        os.replace(tmp, self.path)


store = Store(DATA_DIR / "state.json")

app = FastAPI(title="MEEK control", docs_url=None, redoc_url=None, openapi_url=None)


@app.middleware("http")
async def security_headers(request: Request, call_next):
    resp = await call_next(request)
    resp.headers["Content-Security-Policy"] = (
        "default-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'")
    resp.headers["X-Content-Type-Options"] = "nosniff"
    resp.headers["Referrer-Policy"] = "no-referrer"
    resp.headers["Cache-Control"] = "no-store"
    return resp


# ---------------------------------------------------------------- auth
FAILS: dict = defaultdict(deque)


def client_ip(request: Request) -> str:
    fwd = request.headers.get("x-forwarded-for", "").split(",")[0].strip()
    return fwd or (request.client.host if request.client else "?")


def require_user(request: Request):
    tok = request.cookies.get("session")
    if not tok:
        raise HTTPException(401, "Not signed in")
    try:
        signer.loads(tok, max_age=SESSION_TTL)
    except BadSignature:
        raise HTTPException(401, "Session expired")


def require_device(x_device_token: str = Header("")):
    if not hmac.compare_digest(x_device_token.encode(), DEVICE_TOKEN.encode()):
        raise HTTPException(401, "Bad device token")


class LoginIn(BaseModel):
    password: str = Field(max_length=200)


@app.post("/api/login")
def login(body: LoginIn, request: Request, response: Response):
    ip, now = client_ip(request), time.time()
    q = FAILS[ip]
    while q and now - q[0] > 300:
        q.popleft()
    if len(q) >= 5:
        raise HTTPException(429, "Too many attempts. Try again in a few minutes.")
    if not hmac.compare_digest(body.password.encode(), ADMIN_PASSWORD.encode()):
        q.append(now)
        raise HTTPException(401, "Wrong password")
    q.clear()
    secure = request.url.scheme == "https"
    response.set_cookie("session", signer.dumps({"u": "admin"}), httponly=True, samesite="strict",
                        secure=secure, max_age=SESSION_TTL, path="/")
    return {"ok": True}


@app.post("/api/logout")
def logout(response: Response):
    response.delete_cookie("session", path="/")
    return {"ok": True}


# ---------------------------------------------------------------- config (browser -> server)
class ConfigIn(BaseModel):
    ssid: Optional[str] = Field(None, max_length=64)
    password: Optional[str] = Field(None, max_length=128)   # "" = open network, None = unchanged
    api_key: Optional[str] = Field(None, max_length=300)


@app.put("/api/config", dependencies=[Depends(require_user)])
def put_config(body: ConfigIn):
    if body.ssid is None and body.password is None and body.api_key is None:
        raise HTTPException(400, "Nothing to update")
    if body.ssid is not None and not (1 <= len(body.ssid.encode()) <= 32):
        raise HTTPException(400, "Wi-Fi name must be 1-32 bytes")
    if body.password and not (8 <= len(body.password) <= 63):
        raise HTTPException(400, "Wi-Fi password must be 8-63 characters")
    if body.api_key is not None:
        k = body.api_key.strip()
        if len(k) < 8 or any(c.isspace() for c in k):
            raise HTTPException(400, "That does not look like an API key")
        body.api_key = k
    with store.lock:
        cfg = store.s["config"]
        known_ssid = cfg["ssid"] or store.device.get("wifi", {}).get("ssid") or None
        if body.ssid is not None and body.ssid != known_ssid and body.password is None:
            raise HTTPException(400, "Enter the Wi-Fi password for the new network "
                                     "(tick 'open network' if it has none)")
        if body.password is not None and body.ssid is None and not known_ssid:
            raise HTTPException(400, "Enter the Wi-Fi name together with the password")
        if body.ssid is not None:
            cfg["ssid"] = body.ssid
        elif body.password is not None:
            cfg["ssid"] = known_ssid
        if body.password is not None:
            cfg["password"] = enc(body.password)
        if body.api_key is not None:
            cfg["api_key"] = enc(body.api_key)
        # time-based so versions stay increasing even if the state file is lost
        cfg["version"] = max(cfg["version"] + 1, int(time.time()))
        store.save()
        return {"ok": True, "version": cfg["version"]}


def update_view(cfg: dict, dev: dict, online: bool) -> dict:
    v = cfg["version"]
    if v == 0:
        return {"state": "none", "message": "No changes sent yet.", "version": 0}
    u = dev.get("update") or {}
    if u.get("version") == v and u.get("state") in ("applied", "failed", "warning"):
        return {"state": u["state"], "message": u.get("message", ""), "version": v}
    if dev.get("applied_version", 0) >= v:
        return {"state": "applied", "message": "The device has this configuration.", "version": v}
    msg = "Waiting for the device to pick up the change."
    if not online:
        msg += " The device is offline."
    return {"state": "pending", "message": msg, "version": v}


@app.get("/api/status", dependencies=[Depends(require_user)])
def status():
    with store.lock:
        cfg, dev = store.s["config"], dict(store.device)
    now = time.time()
    seen = dev.get("last_seen")
    online = bool(seen and now - seen < OFFLINE_AFTER)
    return {
        "online": online,
        "seen_ago": None if not seen else int(now - seen),
        "fw": dev.get("fw", ""),
        "wifi": dev.get("wifi", {"connected": False, "ssid": "", "rssi": 0, "ip": ""}),
        "api_key": {"status": dev.get("key_status", "unknown"), "hint": dev.get("key_hint", "")},
        "chatbot_running": bool(dev.get("chatbot_running")) and online,
        "device_error": dev.get("error", ""),
        "update": update_view(cfg, dev, online),
    }


# ---------------------------------------------------------------- chat (browser <-> device)
class ChatIn(BaseModel):
    text: str = Field(min_length=1, max_length=1000)


def expire_messages(now: float):
    for m in store.s["messages"]:
        if m["status"] == "sent" and now - m["sent_at"] > CHAT_TIMEOUT:
            m["status"], m["error"] = "error", "The device did not answer in time."
        elif m["status"] == "queued" and now - m["ts"] > CHAT_TIMEOUT + 30:
            m["status"], m["error"] = "error", "The device is offline."


@app.post("/api/chat", dependencies=[Depends(require_user)])
def chat_send(body: ChatIn):
    with store.lock:
        now = time.time()
        expire_messages(now)
        if sum(m["status"] in ("queued", "sent") for m in store.s["messages"]) >= MAX_IN_FLIGHT:
            raise HTTPException(429, "Wait for the earlier replies first")
        mid = uuid.uuid4().hex[:12]
        store.s["messages"].append({"id": mid, "text": body.text, "status": "queued",
                                    "reply": "", "error": "", "ts": now})
        store.s["messages"] = store.s["messages"][-100:]
        store.save()
        return {"id": mid}


@app.get("/api/chat", dependencies=[Depends(require_user)])
def chat_list():
    with store.lock:
        expire_messages(time.time())
        return [{k: m[k] for k in ("id", "text", "status", "reply", "error")}
                for m in store.s["messages"][-50:]]


# ---------------------------------------------------------------- device API
class WifiRep(BaseModel):
    connected: bool = False
    ssid: str = Field("", max_length=64)
    rssi: int = 0
    ip: str = Field("", max_length=40)


class UpdRep(BaseModel):
    version: int = 0
    state: str = Field("none", max_length=16)
    message: str = Field("", max_length=500)


class Report(BaseModel):
    fw: str = Field("", max_length=32)
    applied_version: int = 0
    wifi: WifiRep = WifiRep()
    key_status: str = Field("unknown", max_length=16)
    key_hint: str = Field("", max_length=8)
    chatbot_running: bool = False
    error: str = Field("", max_length=500)
    update: UpdRep = UpdRep()


@app.post("/api/device/sync", dependencies=[Depends(require_device)])
def device_sync(rep: Report):
    now = time.time()
    with store.lock:
        store.device = {**rep.model_dump(), "last_seen": now}
        cfg = store.s["config"]
        out_cfg = None
        if cfg["version"] > rep.applied_version:
            out_cfg = {"version": cfg["version"]}
            if cfg["ssid"] is not None:
                out_cfg["ssid"] = cfg["ssid"]
            for field, name in (("password", "password"), ("api_key", "api_key")):
                val = dec(cfg[field])
                if val is not None:
                    out_cfg[name] = val
        expire_messages(now)
        msgs, dirty = [], False
        for m in store.s["messages"]:
            if m["status"] == "queued":
                m["status"], m["sent_at"], dirty = "sent", now, True
                msgs.append({"id": m["id"], "text": m["text"]})
        if dirty:
            store.save()
    return {"config": out_cfg, "messages": msgs}


class ReplyIn(BaseModel):
    id: str = Field(max_length=32)
    text: str = Field("", max_length=8000)
    error: str = Field("", max_length=500)


@app.post("/api/device/reply", dependencies=[Depends(require_device)])
def device_reply(body: ReplyIn):
    with store.lock:
        for m in store.s["messages"]:
            if m["id"] == body.id:
                m["reply"], m["error"] = body.text, body.error
                m["status"] = "error" if body.error else "done"
                store.save()
                return {"ok": True}
    raise HTTPException(404, "Unknown message")


@app.get("/healthz")
def healthz():
    return {"ok": True}


app.mount("/static", StaticFiles(directory=BASE / "static"), name="static")


@app.get("/")
def index():
    return FileResponse(BASE / "static" / "index.html")
