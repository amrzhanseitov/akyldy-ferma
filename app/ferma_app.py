# -*- coding: utf-8 -*-
"""«Ақылды ферма» — панель управления роборукой (Arduino Uno, USB 115200).
Запуск: двойной клик по AkyldyFerma.exe. Окно открывается само, плата ищется сама.
v10 (2-тур): камера ESP32-CAM по USB, ИИ-талдау, Telegram-бот через облако Cloudflare.
"""
import sys, os, io, json, time, threading, queue, subprocess, glob, socket, webbrowser, collections, datetime, base64
import urllib.request
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler

import serial
import serial.tools.list_ports

APP = "AkyldyFerma"
FW_VER = 13
BAUD = 115200
PORT_HTTP = 47615
BASE = getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(os.environ.get("APPDATA") or os.path.expanduser("~"), APP)
HIST = os.path.join(DATA, "history")
os.makedirs(HIST, exist_ok=True)
BACKUP = os.path.join(DATA, "backup.json")
EXE_DIR = os.path.dirname(sys.executable if getattr(sys, "frozen", False) else os.path.abspath(__file__))
SHIP = os.path.join(EXE_DIR, "nastroiki.json")   # копия настроек рядом с программой (едет вместе с ней)
PHOTOS = os.path.join(DATA, "photos")
os.makedirs(PHOTOS, exist_ok=True)
CLOUD_URL = os.environ.get("FERMA_CLOUD", "https://minifarm.ard-kz.workers.dev")
CLOUD_KEY = os.environ.get("FERMA_KEY", "")


def cfg_empty(c):
    return not c or not (c.get("poseSet") or c.get("gSet") or c.get("mSet") or c.get("cSet"))


def cfg_valid(c):
    """Копия годится, только если не пустая и без испорченных значений."""
    try:
        if cfg_empty(c) or c.get("bad"):
            return False
        vals = list(c["lo"]) + list(c["hi"]) + [c["gOpen"], c["gClose"]]
        for p in c["poses"]:
            vals += list(p)
        return all(0 <= int(v) <= 180 for v in vals)
    except Exception:
        return False


OWNER = os.path.isdir(os.path.join(EXE_DIR, "arendator"))   # у владельца рядом с exe лежит папка arendator


def best_backup():
    """Возвращает (текст json) самой полезной копии: сначала из AppData, если она не пустая, иначе nastroiki.json."""
    for path in (SHIP, BACKUP):          # сначала эталон владельца, потом своя копия
        try:
            with open(path, encoding="utf-8") as f:
                txt = f.read()
            if cfg_valid(json.loads(txt).get("cfg")):
                return txt
        except Exception:
            pass
    return None
HEX = os.path.join(BASE, "mini_ferma.hex")
KNOWN_VID = {0x2341, 0x2A03, 0x1A86, 0x0403, 0x10C4}
POSES = ["home", "a1", "a2", "a3", "m1", "m2", "m3", "w1", "w2", "w3", "fa", "fg", "scan", "b1", "b2", "b3"]
NOWIN = 0x08000000 if os.name == "nt" else 0


# --------------------------------------------------------------------------- hub
LAST_KINDS = ("conn", "cfg", "st", "cam", "cloud", "ai", "stats", "air")


class Hub:
    def __init__(self):
        self.clients = set()
        self.lock = threading.Lock()
        self.last = {}
        self.log = collections.deque(maxlen=400)
        self.ever = False
        self.empty_since = time.time()

    def add(self):
        q = queue.Queue(maxsize=2000)
        with self.lock:
            self.clients.add(q)
            self.ever = True
        return q

    def remove(self, q):
        with self.lock:
            self.clients.discard(q)
            if not self.clients:
                self.empty_since = time.time()

    def emit(self, obj):
        t = obj.get("t")
        if t in LAST_KINDS:
            self.last[t] = obj
        if t != "st":
            obj.setdefault("ts", time.time())
            self.log.append(obj)
        data = json.dumps(obj, ensure_ascii=False)
        with self.lock:
            for q in list(self.clients):
                try:
                    q.put_nowait(data)
                except queue.Full:
                    pass

    def snapshot(self):
        out = [self.last[k] for k in LAST_KINDS if k in self.last]
        out += [o for o in self.log if o.get("t") not in LAST_KINDS]
        return out


hub = Hub()


def log(text, kind="app"):
    hub.emit({"t": "log", "kind": kind, "text": text})


# ------------------------------------------------------------------------ backup
def write_ship(rec):
    # только у владельца: рядом с exe и в папке arendator. У арендатора эталон не перезаписывается.
    if not OWNER or not cfg_valid(rec.get("cfg")):
        return
    for path in (SHIP, os.path.join(EXE_DIR, "arendator", "nastroiki.json")):
        if os.path.isdir(os.path.dirname(path)):
            try:
                with open(path, "w", encoding="utf-8") as f:
                    json.dump(rec, f, ensure_ascii=False, indent=1)
            except Exception:
                pass


def save_backup(cfg, port):
    try:
        old = None
        if os.path.exists(BACKUP):
            with open(BACKUP, encoding="utf-8") as f:
                old = json.load(f).get("cfg")
        empty = cfg_empty
        if not cfg_valid(cfg) and not empty(cfg):
            return  # испорченные настройки не сохраняем
        if old == cfg:
            if not empty(cfg) and not os.path.exists(SHIP):
                write_ship({"saved": datetime.datetime.now().isoformat(timespec="seconds"), "port": port, "cfg": cfg})
            return
        if old and empty(cfg) and not empty(old):
            return  # пустая плата не затирает хорошую копию
        rec = {"saved": datetime.datetime.now().isoformat(timespec="seconds"), "port": port, "cfg": cfg}
        with open(BACKUP, "w", encoding="utf-8") as f:
            json.dump(rec, f, ensure_ascii=False, indent=1)
        stamp = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
        with open(os.path.join(HIST, f"cfg_{stamp}.json"), "w", encoding="utf-8") as f:
            json.dump(rec, f, ensure_ascii=False)
        files = sorted(glob.glob(os.path.join(HIST, "cfg_*.json")))
        for old_f in files[:-40]:
            os.remove(old_f)
        if not empty(cfg):
            write_ship(rec)
        hub.emit({"t": "backup", "saved": rec["saved"]})
    except Exception as e:
        log(f"Баптаулар көшірмесі сақталмады: {e}", "err")


def restore_lines(c):
    out = []
    for i in range(len(c.get("lo", []))):
        out.append(f"lim {i + 1} {c['lo'][i]} {c['hi'][i]}")
    ps = int(c.get("poseSet", 0))
    for p, name in enumerate(POSES):
        if ps & (1 << p) and p < len(c.get("poses", [])):
            a = c["poses"][p]
            out.append(f"pset {name} {a[0]} {a[1]} {a[2]} {a[3]}")
    if (int(c.get("gSet", 0)) & 3) == 3:
        out.append(f"gset {c['gOpen']} {c['gClose']}")
    if (int(c.get("mSet", 0)) & 3) == 3:
        out.append(f"mset {c['air']} {c['water']}")
    if "dry" in c:
        out.append(f"dry {c['dry']}")
    if "pots" in c:
        out.append(f"pots {c['pots']}")
    if "orange" in c:
        out.append(f"orange {c['orange']}")
    if "aw" in c:
        out.append(f"autow {c['aw']}")
    if "pumpMs" in c:
        out.append(f"pumpms {c['pumpMs']}")
    if (int(c.get("lSet", 0)) & 3) == 3:
        out.append(f"lset {c['ld']} {c['lb']}")
    if "nw" in c:
        out.append(f"night {c['nw']} {c.get('np', 25)}")
    cs = int(c.get("cSet", 0))
    for k in range(3):
        if cs & (1 << k):
            r = c["colRef"][k]
            out.append(f"cset {k} {r[0]} {r[1]} {r[2]}")
    if cs & 8:
        out.append(f"cset 3 0 0 {c['colEmpty']}")
    # коды пульта не восстанавливаем: у каждого свой пульт, а пульт из комплекта и так зашит в прошивку
    out.append("cfg?")
    return out


# -------------------------------------------------------------------------- ports
# Arduino и камера (ESP32-CAM-MB) — оба на CH340. Порт открываем без DTR/RTS (камера не перезагружается,
# Arduino тоже), по первым строкам понимаем, кто это: камера пишет {"t":"cam"...}, Arduino — статус.
probe_lock = threading.Lock()
KINDS = {}


def open_port(dev, timeout=0.2):
    s = serial.Serial()
    s.port, s.baudrate, s.timeout, s.write_timeout = dev, BAUD, timeout, 1
    s.dtr = False
    s.rts = False
    s.open()
    return s


def forget_missing(devs):
    for d in list(KINDS):
        if d not in devs:
            KINDS.pop(d, None)


# -------------------------------------------------------------------------- link
class Link(threading.Thread):
    def __init__(self):
        super().__init__(daemon=True)
        self.ser = None
        self.port = None
        self.manual = os.environ.get("FERMA_PORT") or None
        self.opening = None
        self.paused = False
        self.ready = False
        self.fw = 0
        self.job = "idle"
        self.fifo = collections.deque()
        self.keyed = collections.OrderedDict()
        self.cv = threading.Condition()
        self.last_send = 0.0
        self.last_st = 0.0
        self.wlock = threading.Lock()
        threading.Thread(target=self.writer, daemon=True).start()

    # ---- порты
    @staticmethod
    def ports():
        res = []
        for p in serial.tools.list_ports.comports():
            res.append({"dev": p.device, "desc": p.description, "vid": p.vid or 0})
        return res

    def candidates(self):
        ps = self.ports()
        if self.manual:
            if os.environ.get("FERMA_PORT") == self.manual:
                return [self.manual]
            return [p["dev"] for p in ps if p["dev"] == self.manual]
        forget_missing([p["dev"] for p in ps])
        good = [p["dev"] for p in ps if p["vid"] in KNOWN_VID]
        if not good:
            usb = [p["dev"] for p in ps if p["vid"]]
            if len(usb) == 1:
                good = usb
        busy = {cam.port} if cam.port else set()
        good = [d for d in good if d not in busy and KINDS.get(d) != "cam"]
        good.sort(key=lambda d: 0 if KINDS.get(d) == "ard" else 1)
        return good

    def conn_state(self, ok, **kw):
        d = {"t": "conn", "ok": ok, "port": self.port, "fw": self.fw, "need": FW_VER,
             "manual": self.manual, "ports": self.ports()}
        d.update(kw)
        hub.emit(d)

    # ---- главный цикл
    def run(self):
        last_ports = None
        while True:
            if self.paused:
                time.sleep(0.3)
                continue
            if not self.ser:
                cands = self.candidates()
                ports = [p["dev"] for p in self.ports()]
                if ports != last_ports:
                    last_ports = ports
                    self.conn_state(False, searching=True)
                for dev in cands:
                    if self.paused:
                        break
                    if self.open(dev):
                        break
                if not self.ser:
                    time.sleep(1.2)
                continue
            try:
                raw = self.ser.readline()
            except Exception as e:
                self.drop(f"Платамен байланыс үзілді ({e.__class__.__name__})")
                continue
            if raw:
                self.handle(raw.decode("utf-8", "replace").strip())

    def open(self, dev):
        with probe_lock:
            if dev == cam.port:
                return False
            try:
                s = open_port(dev)
            except Exception as e:
                if KINDS.get(dev) != "cam":
                    log(f"{dev}: ашылмады ({e.__class__.__name__}). Arduino IDE мен порт мониторын жабыңыз.", "err")
                return False
            self.ready = False
            self.opening = dev
            self.ser, self.port, self.fw, self.job = s, dev, 0, "idle"
            self.conn_state(False, searching=True, opening=dev)
            t0, asked, kind = time.time(), False, None
            while time.time() - t0 < 4.5:
                try:
                    raw = s.readline()
                except Exception:
                    break
                if raw:
                    line = raw.decode("utf-8", "replace").strip()
                    if line.startswith('{"t":"cam"'):
                        kind = "cam"
                        break
                    if line.startswith("{"):
                        kind = "ard"
                        if not asked:
                            asked = True
                            try:
                                s.write(b"cfg?\n")
                            except Exception:
                                pass
                    self.handle(line, quiet_conn=True)
                    if self.fw:
                        break
                if not asked and time.time() - t0 > 2.2:
                    asked = True
                    try:
                        s.write(b"cfg?\n")
                    except Exception:
                        pass
            self.opening = None
            if kind == "cam":                     # это камера — отдаём её модулю камеры
                KINDS[dev] = "cam"
                try:
                    s.close()
                except Exception:
                    pass
                self.ser, self.port = None, None
                self.conn_state(False, searching=True)
                return False
            if kind == "ard":
                KINDS[dev] = "ard"
        self.ready = True
        log(f"Қосылды: {dev}" + ("" if self.fw >= FW_VER else " · платаның прошивкасы ескі, жаңарту керек"), "ok")
        self.conn_state(True)
        return True

    def drop(self, why):
        try:
            if self.ser:
                self.ser.close()
        except Exception:
            pass
        self.ser = None
        self.job = "idle"
        log(why, "err")
        self.conn_state(False, searching=True)

    def handle(self, line, quiet_conn=False):
        if not line:
            return
        if line.startswith("{"):
            try:
                obj = json.loads(line)
            except ValueError:
                hub.emit({"t": "log", "kind": "board", "text": line})
                return
            t = obj.get("t")
            if t == "st":
                self.job = obj.get("job", "idle")
                self.last_st = time.time()
            elif t == "cfg":
                v = int(obj.get("v", 0))
                if v != self.fw:
                    self.fw = v
                    if not quiet_conn:
                        self.conn_state(True)
                save_backup(obj, self.port)
            elif t == "hello":
                self.fw = int(obj.get("fw", 0))
            hub.emit(obj)
            for f in (cloud.on_board, stats.on_board):
                try:
                    f(obj)
                except Exception:
                    pass
        else:
            hub.emit({"t": "log", "kind": "board", "text": line})

    # ---- отправка
    def raw_write(self, data):
        with self.wlock:
            if not self.ser:
                return False
            try:
                self.ser.write(data)
                self.last_send = time.time()
                return True
            except Exception:
                return False

    def send(self, line, key=None):
        line = line.strip()
        if not line:
            return
        if line == "!":
            with self.cv:
                self.fifo.clear()
                self.keyed.clear()
            self.raw_write(b"!\n")
            return
        with self.cv:
            if key:
                self.keyed[key] = line
                self.keyed.move_to_end(key)
            else:
                self.fifo.append(line)
            self.cv.notify()

    def can_send(self, keyed):
        if not (self.ser and self.ready and not self.paused):
            return False
        if time.time() - self.last_send < 0.12:
            return False
        if time.time() - self.last_st > 1.5:      # статуса нет (старая прошивка) — не блокируемся
            return True
        return self.job in (("idle", "stopped", "jog") if keyed else ("idle", "stopped"))

    def writer(self):
        while True:
            with self.cv:
                while not (self.fifo or self.keyed):
                    self.cv.wait()
            line = None
            with self.cv:
                if self.fifo and self.can_send(False):
                    line = self.fifo.popleft()
                elif self.keyed and self.can_send(True):
                    _, line = self.keyed.popitem(last=False)
            if line is None:
                time.sleep(0.03)
                continue
            self.raw_write((line + "\n").encode())


link = Link()

# --------------------------------------------------------------------------- cam
class Cam(threading.Thread):
    """ESP32-CAM на программаторе ESP32-CAM-MB, USB. Сама находит порт, снимает по команде snap."""

    def __init__(self):
        super().__init__(daemon=True)
        self.ser = None
        self.port = None
        self.ok = False
        self.fw = 0
        self.flip = 0
        self.last_alive = 0.0
        self.res = queue.Queue()
        self.snap_lock = threading.Lock()
        self.wlock = threading.Lock()

    def state(self):
        hub.emit({"t": "cam", "on": bool(self.ser), "port": self.port, "ok": self.ok, "flip": self.flip})

    def candidates(self):
        if os.environ.get("FERMA_CAM"):
            return [os.environ["FERMA_CAM"]]
        ps = Link.ports()
        devs = [p["dev"] for p in ps]
        forget_missing(devs)
        good = [p["dev"] for p in ps if p["vid"] in KNOWN_VID]
        good = [d for d in good if d not in (link.port, link.opening) and KINDS.get(d) != "ard"]
        good.sort(key=lambda d: 0 if KINDS.get(d) == "cam" else 1)
        return good

    def probe(self, dev):
        with probe_lock:
            if dev in (link.port, link.opening):
                return False
            try:
                s = open_port(dev)
            except Exception:
                return False
            t0, kind, info = time.time(), None, None
            while time.time() - t0 < 2.6:
                try:
                    raw = s.readline()
                except Exception:
                    break
                if raw.startswith(b'{"t":"cam"'):
                    kind = "cam"
                    try:
                        info = json.loads(raw.decode("utf-8", "replace"))
                    except ValueError:
                        info = {}
                    break
                if raw.startswith(b"{"):
                    kind = "ard"
                    break
            if kind == "cam":
                KINDS[dev] = "cam"
                self.ser, self.port, self.last_alive = s, dev, time.time()
                self.on_info(info or {})
                log(f"Камера қосылды: {dev}", "ok")
                self.state()
                return True
            try:
                s.close()
            except Exception:
                pass
            if kind == "ard":
                KINDS[dev] = "ard"
            return False

    def on_info(self, o):
        if "ok" in o:
            self.ok = bool(o["ok"])
        if "fw" in o:
            self.fw = int(o["fw"])
        if "flip" in o:
            self.flip = int(o["flip"])

    def drop(self, why):
        try:
            if self.ser:
                self.ser.close()
        except Exception:
            pass
        self.ser, self.port, self.ok = None, None, False
        self.res.put(None)
        log(why, "err")
        self.state()

    def read_exact(self, n):
        buf, end = bytearray(), time.time() + 8
        while len(buf) < n and time.time() < end:
            chunk = self.ser.read(n - len(buf))
            if chunk:
                buf += chunk
        return bytes(buf)

    def run(self):
        while True:
            if not self.ser:
                if link.paused:
                    time.sleep(0.5)
                    continue
                for dev in self.candidates():
                    if self.probe(dev):
                        break
                if not self.ser:
                    time.sleep(3)
                continue
            try:
                raw = self.ser.readline()
                if raw.startswith(b"JPG "):
                    n = int(raw[4:].strip() or 0)
                    data = self.read_exact(n) if 0 < n < 400000 else b""
                    self.res.put(data if len(data) == n and data[:2] == b"\xff\xd8" else None)
                    self.last_alive = time.time()
                elif raw.startswith(b"{"):
                    o = json.loads(raw.decode("utf-8", "replace"))
                    if o.get("t") == "cam":
                        self.last_alive = time.time()
                        was = (self.ok, self.flip)
                        self.on_info(o)
                        if o.get("err"):
                            self.res.put(None)
                        if was != (self.ok, self.flip):
                            self.state()
            except ValueError:
                pass
            except Exception as e:
                self.drop(f"Камерамен байланыс үзілді ({e.__class__.__name__})")
                continue
            if self.ser and time.time() - self.last_alive > 6:
                self.drop("Камера жауап бермейді")

    def write(self, line):
        with self.wlock:
            if self.ser:
                try:
                    self.ser.write((line + "\n").encode())
                    return True
                except Exception:
                    pass
        return False

    def snap(self, flash=False):
        if not self.ser:
            raise RuntimeError("Камера қосылмаған")
        with self.snap_lock:
            while not self.res.empty():
                self.res.get_nowait()
            self.write("snap 1" if flash else "snap")
            try:
                data = self.res.get(timeout=12)
            except queue.Empty:
                data = None
            if not data:
                raise RuntimeError("Камера суретке түсіре алмады")
            return data


cam = Cam()


# ---------------------------------------------------------------- leaf analysis
def leaf_stats(jpeg):
    """Жапырақтың түсін пиксельдер бойынша санау (интернетсіз)."""
    from PIL import Image
    im = Image.open(io.BytesIO(jpeg)).convert("RGB")
    im.thumbnail((200, 200))
    tot = g = y = b = 0
    vsum = 0
    for h, s, v in im.convert("HSV").getdata():
        tot += 1
        vsum += v
        if v < 40 or s < 55:
            continue
        d = h * 360 / 255
        if 72 <= d <= 170:
            g += 1
        elif 42 <= d < 72:
            y += 1
        elif 12 <= d < 42:
            if v < 175:
                b += 1
            elif s < 150:
                y += 1
    plant = g + y + b
    pct = lambda x: round(100 * x / plant) if plant else 0
    bright = vsum / max(tot, 1)
    st = {"plant": round(100 * plant / max(tot, 1)), "green": pct(g), "yellow": pct(y), "brown": pct(b),
          "light": round(bright * 100 / 255), "dark": bright < 55}
    if st["dark"]:
        st["leaf"] = "dark"
    elif st["plant"] < 4:
        st["leaf"] = "none"
    elif st["yellow"] + st["brown"] < 15:
        st["leaf"] = "ok"
    elif st["brown"] >= st["yellow"]:
        st["leaf"] = "brown"
    else:
        st["leaf"] = "yellow"
    return st


def offline_text(d, st):
    """Бағдарламаның өз қорытындысы: датчиктер + жапырақ түсі, күнделікті қазақ тілінде."""
    mp, dry = d.get("mp"), d.get("dry") or 40
    soil = None
    if mp is not None:
        if mp < dry:
            soil = ("dry", f"Топырақ құрғақ ({mp}%)")
        elif mp > 85:
            soil = ("wet", f"Топырақ тым дымқыл ({mp}%)")
        else:
            soil = ("ok", f"Топырақ ылғалдылығы қалыпты ({mp}%)")
    leaf = None
    if st:
        leaf = {"ok": "жапырақтары жасыл, сау", "yellow": "жапырақтары сарғая бастады",
                "brown": "кейбір жапырақтары қурай бастаған", "dark": "сурет қараңғы, жапырақты анық көру қиын",
                "none": "камерада өсімдік анық көрінбейді"}[st["leaf"]]
    first = [x for x in (soil[1] if soil else None, leaf) if x]
    if soil and soil[0] == "dry":
        first.append("суару керек")
    elif soil and soil[0] == "wet":
        first.append("біраз уақыт суармай тұру керек")
    elif st and st["leaf"] in ("yellow", "brown"):
        first.append("жарық пен қоректі тексерген жөн")
    out = []
    if first:
        s = ", ".join(first)
        out.append(s[0].upper() + s[1:] + ".")
    tc, ha = d.get("tc"), d.get("ha")
    if tc is not None:
        if tc > 30:
            out.append(f"Ауа ыстық ({tc}°C), өсімдікті көлеңкеге қойған дұрыс.")
        elif tc < 15:
            out.append(f"Ауа салқын ({tc}°C), өсімдікті жылырақ жерге қойыңыз.")
    if ha is not None:
        if ha < 30:
            out.append(f"Ауа құрғақ ({ha}%), жапырақтарға аздап су бүркуге болады.")
        elif ha > 80:
            out.append(f"Ауа тым ылғалды ({ha}%), бөлмені желдетіңіз.")
    if d.get("nt"):
        out.append("Қазір түн, сондықтан автосуару таңертеңге дейін демалып тұр." if d.get("nw") else "Қазір түн.")
    if not out:
        out.append("Барлық көрсеткіш қалыпты." if mp is not None or tc is not None else "Датчиктерден мәлімет әлі келген жоқ.")
    return " ".join(out)


# ------------------------------------------------------------------------- cloud
class Cloud(threading.Thread):
    """Облако: показания раз в 5 с, команды из Telegram-бота, ИИ-талдау."""

    def __init__(self):
        super().__init__(daemon=True)
        self.ok = None
        self.info = {}
        self.err = ""
        self.want_pin = False
        self.pending = {}
        self.last_auto = 0.0
        self.last_emit = None

    def req(self, path, obj, timeout=10):
        data = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        r = urllib.request.Request(CLOUD_URL + path, data=data, method="POST",
                                   headers={"content-type": "application/json", "x-key": CLOUD_KEY,
                                            "user-agent": f"AkyldyFerma/{FW_VER}"})
        with urllib.request.urlopen(r, timeout=timeout) as f:
            return json.loads(f.read().decode("utf-8"))

    def sensors(self):
        ard = bool(link.ser and link.ready)
        st = hub.last.get("st") or {}
        cfg = hub.last.get("cfg") or {}
        d = {"ard": ard, "cam": bool(cam.ser), "busy": bool(st.get("busy")) if ard else False,
             "aw": cfg.get("aw"), "nw": cfg.get("nw"), "dry": cfg.get("dry")}
        try:
            td = stats.day()
            d["today"] = {"water": td["water"], "ml": round(td["pumpS"] * PUMP_ML_S), "red": td["red"], "green": td["green"]}
        except NameError:
            pass
        if ard:
            mp = (st.get("mp") or [-1])[0]
            d.update({"mp": mp if mp is not None and mp >= 0 else None,
                      "tc": st.get("tc") if st.get("tc", -128) > -100 else None,
                      "ha": st.get("ha") if st.get("ha", -1) >= 0 else None,
                      "lx": st.get("lx") if st.get("lx", -1) >= 0 else None,
                      "nt": int(st.get("nt") or 0), "job": st.get("job")})
        # нет DHT11 -> берём температуру и влажность, которые камера прочитала с комнатного термометра
        if d.get("tc") is None and d.get("ha") is None and air_fresh():
            d.update({"tc": AIR["t"], "ha": AIR["h"], "airCam": True})
        return d

    def publish(self):
        o = {"t": "cloud", "ok": self.ok, "err": self.err, "pin": self.info.get("pin"), "chats": self.info.get("chats", 0),
             "bot": self.info.get("bot"), "tg": self.info.get("tg")}
        key = json.dumps(o, sort_keys=True)
        if key != self.last_emit:
            self.last_emit = key
            hub.emit(o)

    def run(self):
        while True:
            try:
                r = self.req("/api/sync", {"d": self.sensors(), "newPin": self.want_pin}, timeout=10)
                self.want_pin = False
                if self.ok is not True:
                    log("Бұлтқа қосылды: Telegram-бот пен ИИ жұмыс істейді", "ok")
                self.ok, self.err, self.info = True, "", r
                for c in r.get("cmds") or []:
                    self.handle_cmd(c)
            except Exception as e:
                if self.ok is not False:
                    log("Интернет жоқ немесе бұлт жауап бермейді: ИИ мен бот уақытша жұмыс істемейді, қалғаны істейді", "err")
                self.ok, self.err = False, e.__class__.__name__
            self.publish()
            time.sleep(5 if self.ok else 10)

    def event(self, text, chat=None):
        def go():
            try:
                self.req("/api/event", {"text": text, "chat": chat}, timeout=10)
            except Exception:
                pass
        threading.Thread(target=go, daemon=True).start()

    def handle_cmd(self, c):
        cmd, chat = c.get("c", ""), c.get("chat")
        if cmd == "!":
            link.send("!")
            log("Telegram: Тоқта", "ok")
            self.event("⛔ Робот тоқтатылды.", chat)
        elif cmd.startswith("run "):
            n = int(cmd.split()[1])
            st = hub.last.get("st") or {}
            if not (link.ser and link.ready):
                self.event("🤖 Робот (Arduino) ноутбукке қосылмаған.", chat)
            elif st.get("busy"):
                self.event("🤖 Робот қазір басқа жұмыс істеп тұр.", chat)
            else:
                self.pending[n] = {"chat": chat, "water": False, "mp": None, "cls": None, "at": time.time()}
                log(f"Telegram: {ACT_NAMES.get(n, n)} командасы", "ok")
                link.send(f"run {n}")
        elif cmd in ("snap", "report"):
            threading.Thread(target=analyze_job, daemon=True,
                             kwargs={"tg": chat if cmd == "snap" else "all",
                                     "title": "🌿 ИИ-көз" if cmd == "snap" else "🌅 Күнделікті есеп"}).start()

    def on_board(self, o):
        t = o.get("t")
        if t == "st":
            n = o.get("cmd")
            if n in self.pending and o.get("pump"):
                self.pending[n]["water"] = True
        elif t == "moist" and o.get("pot") == 0:
            for p in self.pending.values():
                p["mp"] = o.get("pct")
        elif t == "vote":
            cls = "none" if o.get("none", 0) > o.get("red", 0) and o.get("none", 0) > o.get("green", 0) else (
                "red" if o.get("red", 0) >= o.get("green", 0) else "green")
            for p in self.pending.values():
                p["cls"] = cls
        elif t == "done":
            p = self.pending.pop(o.get("cmd"), None)
            if p:
                self.event(self.result_text(o.get("cmd"), o, p), p["chat"])
        elif t == "auto" and o.get("what") == "water":
            if time.time() - self.last_auto > 1800:
                self.last_auto = time.time()
                self.event("💧 Топырақ құрғады, ферма өзі суарды.", "all")

    def result_text(self, n, o, p):
        if o.get("stop"):
            return f"⛔ «{ACT_NAMES.get(n, n)}» тоқтатылды."
        cfg = hub.last.get("cfg") or {}
        dry = cfg.get("dry", 40)
        out = []
        if n in (1, 2, 5) and p["mp"] is not None:
            mp = p["mp"]
            if n == 1:
                out.append(f"🔍 Тексерілді: топырақ ылғалдылығы {mp}% ({'құрғақ' if mp < dry else 'қалыпты'}).")
            elif p["water"]:
                out.append(f"💧 Топырақ құрғақ болды ({mp}%), сорғы құмыраны суарды.")
            else:
                out.append(f"🌱 Суару керек болмады: топырақ ылғалды ({mp}%).")
        if n in (4, 5):
            out.append({"red": "🍅 Қызыл (піскен) қызанақ ортақ бакқа салынды.",
                        "green": "🟢 Жасыл (піспеген) қызанақ қоқыс жәшігіне салынды.",
                        "none": "🍅 Түсі анықталмады, қызанақ лункаға қайта қойылды. Қайталап көріңіз."}.get(p["cls"], "⚠️ Сұрыптау аяқталмады."))
        if not out:
            out.append(f"✅ «{ACT_NAMES.get(n, n)}» орындалды." if o.get("ok") else f"⚠️ «{ACT_NAMES.get(n, n)}» аяқталмады.")
        return "\n".join(out)


ACT_NAMES = {1: "Тексеру", 2: "Суару", 3: "Нәтиже", 4: "Сұрыптау", 5: "Авто"}
cloud = Cloud()

# ------------------------------------------------------------------------- stats
PUMP_ML_S = 25          # маленькая погружная помпа 3-5V: примерно 1,5 л/мин


class Stats(threading.Thread):
    """Статистика: суару, сұрыптау, ИИ-талдау по дням + показания датчиков каждые 2 мин (7 күн)."""
    FILE = os.path.join(DATA, "stats.json")
    STEP = 120

    def __init__(self):
        super().__init__(daemon=True)
        self.lock = threading.Lock()
        self.days, self.samples, self.since = {}, [], time.time()
        try:
            with open(self.FILE, encoding="utf-8") as f:
                d = json.load(f)
            self.days, self.samples, self.since = d.get("days", {}), d.get("samples", []), d.get("since", time.time())
        except Exception:
            pass
        self.pump_on = None
        self.dirty = False
        self.last_save = 0.0

    @staticmethod
    def today():
        return datetime.date.today().isoformat()

    def day(self, k=None):
        k = k or self.today()
        return self.days.setdefault(k, {"water": 0, "pumpS": 0.0, "red": 0, "green": 0, "none": 0, "ai": 0})

    def add(self, key, n=1):
        with self.lock:
            self.day()[key] = round(self.day()[key] + n, 1)
            self.dirty = True
        self.publish()

    def on_board(self, o):
        t = o.get("t")
        if t == "st":
            p = int(o.get("pump") or 0)
            if p and self.pump_on is None:
                self.pump_on = time.time()
                self.add("water")
            elif not p and self.pump_on is not None:
                self.add("pumpS", min(time.time() - self.pump_on, 120))
                self.pump_on = None
        elif t == "vote":
            r, g, n = o.get("red", 0), o.get("green", 0), o.get("none", 0)
            self.add("none" if n > r and n > g else ("red" if r >= g else "green"))

    def sample(self):
        d = cloud.sensors()
        if not d.get("ard"):
            return
        row = [int(time.time()), d.get("mp"), d.get("tc"), d.get("ha"), d.get("lx")]
        if all(v is None for v in row[1:]):
            return
        with self.lock:
            self.samples.append(row)
            cut = time.time() - 7 * 86400
            while self.samples and self.samples[0][0] < cut:
                self.samples.pop(0)
            self.dirty = True
        self.publish()

    def reset(self):
        with self.lock:
            self.days, self.samples, self.since, self.dirty = {}, [], time.time(), True
        self.save(force=True)
        self.publish()

    def save(self, force=False):
        with self.lock:
            if not self.dirty or (not force and time.time() - self.last_save < 60):
                return
            keep = sorted(self.days)[-60:]
            self.days = {k: self.days[k] for k in keep}
            data = json.dumps({"days": self.days, "samples": self.samples, "since": self.since})
            self.dirty, self.last_save = False, time.time()
        try:
            tmp = self.FILE + ".tmp"
            with open(tmp, "w", encoding="utf-8") as f:
                f.write(data)
            os.replace(tmp, self.FILE)
        except Exception:
            pass

    def summary(self):
        with self.lock:
            tot = {"water": 0, "pumpS": 0, "red": 0, "green": 0, "none": 0, "ai": 0}
            for v in self.days.values():
                for k in tot:
                    tot[k] += v.get(k, 0)
            last7 = []
            for i in range(6, -1, -1):
                k = (datetime.date.today() - datetime.timedelta(days=i)).isoformat()
                v = self.days.get(k, {})
                last7.append({"d": k, "water": v.get("water", 0), "red": v.get("red", 0), "green": v.get("green", 0)})
            cut = time.time() - 86400
            s24 = [r for r in self.samples if r[0] >= cut]
            return {"t": "stats", "today": dict(self.day()), "total": tot, "days": last7, "samples": s24,
                    "since": self.since, "mlS": PUMP_ML_S}

    def publish(self):
        hub.emit(self.summary())

    def run(self):
        time.sleep(20)
        while True:
            try:
                self.sample()
                self.save()
            except Exception:
                pass
            time.sleep(self.STEP)


stats = Stats()

ai_lock = threading.Lock()


def save_photo(jpeg):
    ts = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
    with open(os.path.join(PHOTOS, "last.jpg"), "wb") as f:
        f.write(jpeg)
    with open(os.path.join(PHOTOS, f"ferma_{ts}.jpg"), "wb") as f:
        f.write(jpeg)
    for old in sorted(glob.glob(os.path.join(PHOTOS, "ferma_*.jpg")))[:-60]:
        try:
            os.remove(old)
        except Exception:
            pass
    return ts


# ------------------------------------------------- воздух с фото термометра (вместо DHT11)
AIR = {"t": None, "h": None, "at": 0.0, "by": None}
AIR_EVERY = 10 * 60


def air_fresh():
    return AIR["at"] and time.time() - AIR["at"] < 45 * 60 and (AIR["t"] is not None or AIR["h"] is not None)


def dht_ok():
    st = hub.last.get("st") or {}
    return bool(link.ser and link.ready) and (st.get("tc", -128) > -100 or st.get("ha", -1) >= 0)


def read_meter(jpeg, quiet=True):
    """Фото -> бұлттағы ИИ термометр-гигрометрдің экранындағы санды оқиды."""
    try:
        r = cloud.req("/api/meter", {"img": base64.b64encode(jpeg).decode()}, timeout=30)
    except Exception:
        if not quiet:
            hub.emit({"t": "toast", "kind": "err", "text": "Термометрді оқу үшін интернет керек"})
        return False
    if r.get("t") is None and r.get("h") is None:
        if not quiet:
            hub.emit({"t": "toast", "kind": "err", "text": "Камера термометрдің экранын көрмеді. Термометрді кадрға, камераға қаратып қойыңыз."})
        hub.emit({"t": "air", "t_": AIR["t"], "h": AIR["h"], "at": AIR["at"], "miss": True})
        return False
    if r.get("t") is not None:
        AIR["t"] = r["t"]
    if r.get("h") is not None:
        AIR["h"] = r["h"]
    AIR["at"], AIR["by"] = time.time(), r.get("by")
    hub.emit({"t": "air", "t_": AIR["t"], "h": AIR["h"], "at": AIR["at"], "miss": False})
    log(f"Термометр (камера): {AIR['t']}°C, {AIR['h']}%", "ok")
    return True


def air_loop():
    time.sleep(40)
    while True:
        try:
            if cam.ser and cloud.ok and not dht_ok() and ai_lock.acquire(blocking=False):
                try:
                    read_meter(cam.snap(False))
                finally:
                    ai_lock.release()
        except Exception:
            pass
        time.sleep(AIR_EVERY)


def air_now():
    if not cam.ser:
        return hub.emit({"t": "toast", "kind": "err", "text": "Камера қосылмаған"})
    if not ai_lock.acquire(blocking=False):
        return hub.emit({"t": "toast", "kind": "err", "text": "Талдау жүріп жатыр, сәл күтіңіз"})
    try:
        hub.emit({"t": "toast", "kind": "ok", "text": "Камера термометрді оқып жатыр…"})
        jpeg = cam.snap(False)
        save_photo(jpeg)
        hub.emit({"t": "ai", "state": "photo", "photo": datetime.datetime.now().strftime("%Y%m%d_%H%M%S"), "stats": leaf_stats(jpeg)})
        read_meter(jpeg, quiet=False)
    except Exception as e:
        hub.emit({"t": "toast", "kind": "err", "text": str(e)})
    finally:
        ai_lock.release()


def analyze_job(flash=False, tg=None, title=None, only_photo=False):
    """Сурет -> пиксель талдауы -> ИИ (бұлтта) -> бағдарламада және ботта көрсету."""
    if not ai_lock.acquire(blocking=False):
        hub.emit({"t": "toast", "kind": "err", "text": "Талдау жүріп жатыр, сәл күтіңіз"})
        return
    try:
        hub.emit({"t": "ai", "state": "run", "step": "photo"})
        jpeg, cam_err, st, ts = None, None, None, None
        if cam.ser:
            try:
                jpeg = cam.snap(flash)
                ts = save_photo(jpeg)
                st = leaf_stats(jpeg)
            except Exception as e:
                cam_err = str(e)
        else:
            cam_err = "Камера қосылмаған"
        if jpeg and not only_photo and not dht_ok() and cloud.ok is not False:
            hub.emit({"t": "ai", "state": "run", "step": "meter", "photo": ts, "stats": st})
            read_meter(jpeg)
        d = cloud.sensors()
        off = offline_text(d, st)
        if only_photo:
            hub.emit({"t": "ai", "state": "photo", "photo": ts, "stats": st, "camErr": cam_err, "text": off, "src": "offline", "d": d})
            return
        hub.emit({"t": "ai", "state": "run", "step": "ai", "photo": ts, "stats": st, "camErr": cam_err})
        res = None
        if cloud.ok is not False:
            try:
                res = cloud.req("/api/analyze", {"d": d, "off": {"stats": st, "text": off},
                                                 "img": base64.b64encode(jpeg).decode() if jpeg else None,
                                                 "tg": tg, "title": title}, timeout=45)
            except Exception:
                res = None
        if res and res.get("ok"):
            text, src, note = res.get("text") or off, "ai" if res.get("ai") else "offline", res.get("note") or ""
        else:
            text, src, note = off, "offline", "Интернет жоқ, сондықтан бағдарлама өзі талдады."
            if tg:
                log("Ботқа сурет жіберілмеді: интернет жоқ", "err")
        stats.add("ai")
        hub.emit({"t": "ai", "state": "ok", "text": text, "src": src, "note": note, "stats": st, "photo": ts,
                  "camErr": cam_err, "d": d, "at": time.time()})
        log("ИИ-талдау: " + text, "ok")
    except Exception as e:
        hub.emit({"t": "ai", "state": "fail", "text": f"Талдау жасалмады: {e}"})
    finally:
        ai_lock.release()



# ------------------------------------------------------------------------- flash
def find_avrdude():
    roots = [os.path.join(BASE, "avrdude")]
    la = os.environ.get("LOCALAPPDATA", "")
    roots += sorted(glob.glob(os.path.join(la, "Arduino15", "packages", "arduino", "tools", "avrdude", "*")), reverse=True)
    for r in roots:
        exe = os.path.join(r, "bin", "avrdude.exe")
        conf = os.path.join(r, "etc", "avrdude.conf")
        if os.path.exists(exe) and os.path.exists(conf):
            return exe, conf
    for pf in (os.environ.get("ProgramFiles(x86)", ""), os.environ.get("ProgramFiles", "")):
        exe = os.path.join(pf, "Arduino", "hardware", "tools", "avr", "bin", "avrdude.exe")
        conf = os.path.join(pf, "Arduino", "hardware", "tools", "avr", "etc", "avrdude.conf")
        if os.path.exists(exe):
            return exe, conf
    return None, None


flash_lock = threading.Lock()


def flash():
    if not flash_lock.acquire(blocking=False):
        return
    try:
        exe, conf = find_avrdude()
        port = link.port or (link.candidates() or [None])[0]
        if not exe:
            hub.emit({"t": "flash", "state": "fail", "msg": "avrdude табылмады"})
            return
        if not port:
            hub.emit({"t": "flash", "state": "fail", "msg": "Плата қосылмаған"})
            return
        hub.emit({"t": "flash", "state": "run", "msg": f"{port} портындағы платаға прошивка жүктелуде…"})
        link.paused = True
        time.sleep(0.4)
        if link.ser:
            try:
                link.ser.close()
            except Exception:
                pass
            link.ser = None
        ok = False
        for baud in (115200, 57600):
            cmd = [exe, "-C", conf, "-p", "atmega328p", "-c", "arduino", "-P", port, "-b", str(baud), "-D",
                   "-U", f"flash:w:{HEX}:i"]
            try:
                r = subprocess.run(cmd, capture_output=True, text=True, timeout=90, creationflags=NOWIN)
                tail = (r.stderr or "").strip().splitlines()[-3:]
                for ln in tail:
                    log(ln, "board")
                if r.returncode == 0:
                    ok = True
                    break
            except Exception as e:
                log(f"avrdude: {e}", "err")
        hub.emit({"t": "flash", "state": "ok" if ok else "fail",
                  "msg": "Прошивка жүктелді" if ok else "Прошивка жүктелмеді. Arduino IDE-ді жауып, қайталап көріңіз."})
    finally:
        link.paused = False
        flash_lock.release()


# -------------------------------------------------------------------------- http
def read_ui():
    with open(os.path.join(BASE, "ui.html"), encoding="utf-8") as f:
        return f.read()


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        if not n:
            return {}
        try:
            return json.loads(self.rfile.read(n).decode("utf-8"))
        except ValueError:
            return {}

    def reply(self, code=200, data=b"{}", ctype="application/json; charset=utf-8"):
        if isinstance(data, str):
            data = data.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path in ("/", "/index.html"):
            return self.reply(200, read_ui(), "text/html; charset=utf-8")
        if self.path == "/events":
            return self.events()
        if self.path == "/backup":
            txt = best_backup()
            if txt:
                return self.reply(200, txt)
            return self.reply(404, b'{"err":"none"}')
        if self.path.startswith("/photo/last.jpg"):
            try:
                with open(os.path.join(PHOTOS, "last.jpg"), "rb") as f:
                    return self.reply(200, f.read(), "image/jpeg")
            except Exception:
                return self.reply(404, b"{}")
        if self.path == "/info":
            exe, _ = find_avrdude()
            return self.reply(200, json.dumps({"fwApp": FW_VER, "avrdude": bool(exe), "hex": os.path.exists(HEX),
                                               "data": DATA}, ensure_ascii=False))
        self.reply(404, b"{}")

    def do_POST(self):
        b = self.body()
        if self.path == "/cmd":
            link.send(str(b.get("line", "")), b.get("key"))
        elif self.path == "/stop":
            link.send("!")
        elif self.path == "/port":
            link.manual = b.get("port") or None
            if link.ser and link.manual and link.port != link.manual:
                link.drop("Порт ауыстырылуда…")
            link.conn_state(bool(link.ser), searching=not link.ser)
        elif self.path == "/restore":
            cfg = b.get("cfg") or {}
            lines = restore_lines(cfg)
            for ln in lines:
                link.send(ln)
            log(f"Баптауларды қалпына келтіру: платаға {len(lines)} команда жіберілді", "ok")
        elif self.path == "/flash":
            threading.Thread(target=flash, daemon=True).start()
        elif self.path == "/ai/run":
            threading.Thread(target=analyze_job, daemon=True,
                             kwargs={"flash": bool(b.get("flash")), "only_photo": bool(b.get("photo"))}).start()
        elif self.path == "/cam/flip":
            cam.write(f"flip {1 if b.get('v') else 0}")
        elif self.path == "/cloud/pin":
            cloud.want_pin = True
        elif self.path == "/air/read":
            threading.Thread(target=air_now, daemon=True).start()
        elif self.path == "/stats/reset":
            stats.reset()
        elif self.path == "/stats/now":
            stats.sample()
        self.reply(200)

    def events(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "keep-alive")
        self.end_headers()
        q = hub.add()
        try:
            for obj in hub.snapshot():
                self.wfile.write(f"data: {json.dumps(obj, ensure_ascii=False)}\n\n".encode("utf-8"))
            self.wfile.flush()
            while True:
                try:
                    data = q.get(timeout=10)
                    self.wfile.write(f"data: {data}\n\n".encode("utf-8"))
                except queue.Empty:
                    self.wfile.write(b": ping\n\n")
                self.wfile.flush()
        except Exception:
            pass
        finally:
            hub.remove(q)
        self.close_connection = True


# ------------------------------------------------------------------------ window
def browser_cmd(url):
    pf = [os.environ.get("ProgramFiles(x86)", ""), os.environ.get("ProgramFiles", ""), os.environ.get("LOCALAPPDATA", "")]
    names = [r"Microsoft\Edge\Application\msedge.exe", r"Google\Chrome\Application\chrome.exe"]
    for n in names:
        for root in pf:
            p = os.path.join(root, n)
            if root and os.path.exists(p):
                prof = os.path.join(DATA, "window")
                return [p, f"--app={url}", f"--user-data-dir={prof}", "--window-size=1400,900",
                        "--no-first-run", "--no-default-browser-check", "--disable-features=Translate"]
    return None


def open_window(url):
    cmd = browser_cmd(url)
    if cmd:
        try:
            subprocess.Popen(cmd, creationflags=NOWIN)
            return
        except Exception:
            pass
    webbrowser.open(url)


def watchdog():
    t0 = time.time()
    while True:
        time.sleep(2)
        with hub.lock:
            n = len(hub.clients)
        if hub.ever and n == 0 and time.time() - hub.empty_since > 8:
            os._exit(0)
        if not hub.ever and time.time() - t0 > 120:
            os._exit(0)


def main():
    try:
        srv = ThreadingHTTPServer(("127.0.0.1", PORT_HTTP), H)
    except OSError:
        # порт занят: если это уже запущенная «Ақылды ферма» — просто открываем окно
        try:
            import urllib.request
            with urllib.request.urlopen(f"http://127.0.0.1:{PORT_HTTP}/info", timeout=2) as r:
                if b"fwApp" in r.read():
                    open_window(f"http://127.0.0.1:{PORT_HTTP}/")
                    return
        except Exception:
            pass
        srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
    srv.daemon_threads = True
    url = f"http://127.0.0.1:{srv.server_address[1]}/"
    link.start()
    cam.start()
    cloud.start()
    stats.start()
    threading.Thread(target=air_loop, daemon=True).start()
    stats.publish()
    threading.Thread(target=watchdog, daemon=True).start()
    if not os.environ.get("FERMA_NOWIN"):
        threading.Timer(0.3, open_window, args=(url,)).start()
    srv.serve_forever()


if __name__ == "__main__":
    main()
