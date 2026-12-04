import os, sys, io, json, base64, zipfile, threading, http.server, socketserver
from pathlib import Path
from PyQt6.QtCore import QUrl, QTimer
from PyQt6.QtWidgets import QApplication
from PyQt6.QtWebEngineWidgets import QWebEngineView
from PyQt6.QtWebEngineCore import QWebEnginePage, QWebEngineProfile, QWebEngineScript

WS = Path("/working_dir/c_75d4f879fa05c2b4/artifacts/file_generation/ttl=63d/intermediate/YomiTanDesktop_WebSample")
YOMI_DIR = WS / "yomitan"
OUT_DIR = WS / "tests/audit_pass3"
OUT_DIR.mkdir(parents=True, exist_ok=True)
SHIM_JS = (YOMI_DIR / "desktop/yomitan-desktop-shim.js").read_text("utf-8")

# Build a real valid Yomitan v3 dictionary .zip in memory for live IndexedDB import test
buf = io.BytesIO()
with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as zf:
    zf.writestr("index.json", json.dumps({
        "title": "Jitendex-Sample [2026-11-28]",
        "format": 3,
        "revision": "2026.11.28",
        "sequenced": True
    }))
    zf.writestr("term_bank_1.json", json.dumps([
        ["寒い", "さむい", "adj-i", "adj-i", 100, ["cold (e.g. weather)", "uninteresting (esp. joke); lame; dull"], 1, ""],
        ["寒い", "さぶい", "adj-i", "adj-i", 50, ["cold (dialectal)"], 2, ""],
        ["寒", "かん", "n", "", 30, ["midwinter; cold season"], 3, ""],
        ["買う", "かう", "v5u vt", "v5", 100, ["to buy; to purchase"], 4, ""],
        ["売る", "うる", "v5r vt", "v5", 95, ["to sell"], 5, ""]
    ], ensure_ascii=False))
DICT_B64 = base64.b64encode(buf.getvalue()).decode("ascii")

class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=str(YOMI_DIR), **kwargs)
    def log_message(self, fmt, *args):
        pass

httpd = socketserver.TCPServer(("127.0.0.1", 0), QuietHandler)
port = httpd.server_address[1]
threading.Thread(target=httpd.serve_forever, daemon=True).start()
BASE = f"http://127.0.0.1:{port}"
print(f"LOCAL_SERVER={BASE}", flush=True)

app = QApplication(sys.argv)
profile = QWebEngineProfile("yomi_audit_p3", app)
profile.setPersistentCookiesPolicy(QWebEngineProfile.PersistentCookiesPolicy.NoPersistentCookies)

script = QWebEngineScript()
script.setName("yomitan_shim")
script.setSourceCode(SHIM_JS)
script.setInjectionPoint(QWebEngineScript.InjectionPoint.DocumentCreation)
script.setWorldId(QWebEngineScript.ScriptWorldId.MainWorld)
script.setRunsOnSubFrames(True)
profile.scripts().insert(script)

console_errors = []
class AuditPage(QWebEnginePage):
    def __init__(self, tag, prof, parent=None):
        super().__init__(prof, parent)
        self.tag = tag
    def javaScriptConsoleMessage(self, level, msg, line, src):
        if int(level.value) >= 2:
            entry = f"[{self.tag}][ERR][{src}:{line}] {msg}"
            console_errors.append(entry)
            print(entry, flush=True)

shell_view = QWebEngineView()
shell_page = AuditPage("SHELL", profile, shell_view)
shell_view.setPage(shell_page)
shell_view.resize(1280, 820)
shell_view.show()

popup_view = QWebEngineView()
popup_page = AuditPage("POPUP", profile, popup_view)
popup_view.setPage(popup_page)
popup_view.resize(540, 420)
popup_view.show()

shell_view.load(QUrl(f"{BASE}/desktop/desktop-shell.html"))

def step1_import_dict():
    print("--- STEP 1: Capturing Search tab & Importing real Yomitan ZIP into IndexedDB ---", flush=True)
    shell_view.grab().save(str(OUT_DIR / "01_shell_search.png"))
    js_import = f"""
    (async () => {{
        const b64 = "{DICT_B64}";
        const bin = atob(b64);
        const arr = new Uint8Array(bin.length);
        for (let i = 0; i < bin.length; i++) arr[i] = bin.charCodeAt(i);
        const {{DictionaryImporter}} = await import(location.origin + '/js/dictionary/dictionary-importer.js');
        const {{DictionaryImporterMediaLoader}} = await import(location.origin + '/js/dictionary/dictionary-importer-media-loader.js');
        const importer = new DictionaryImporter(new DictionaryImporterMediaLoader());
        const db = window.__YOMITAN_BACKEND_INSTANCE__._dictionaryDatabase;
        const res = await importer.importDictionary(db, arr.buffer, {{prefixWildcardsSupported: false}}, () => {{}});
        // Enable imported dictionary in Yomitan profile options
        const opts = await chrome.runtime.sendMessage({{action: 'optionsGetFull'}});
        const full = opts.result || opts;
        full.profiles[0].options.dictionaries.push({{
            name: res.result.title,
            alias: res.result.title,
            enabled: true,
            allowSecondarySearches: false,
            definitionsCollapsible: 'not-collapsible',
            partsOfSpeechFilter: true,
            useDeinflections: true,
            styles: ''
        }});
        await chrome.runtime.sendMessage({{action: 'setAllSettings', params: {{value: full, source: 'audit'}}}});
        // Test Yomitan real termsFind okurigana deinflection!
        const r1 = await chrome.runtime.sendMessage({{
            action: 'termsFind',
            params: {{ text: '買いましょう。', details: {{matchType: 'exact', deinflect: true}}, optionsContext: {{index: 0, current: true}} }}
        }});
        const r2 = await chrome.runtime.sendMessage({{
            action: 'termsFind',
            params: {{ text: '寒い日でした', details: {{matchType: 'exact', deinflect: true}}, optionsContext: {{index: 0, current: true}} }}
        }});
        const t1 = r1.result || r1;
        const t2 = r2.result || r2;
        window.__AUDIT_OKURI__ = JSON.stringify({{
            imported: res.result.title,
            kaimashou_len: t1.originalTextLength,
            kaimashou_entries: (t1.dictionaryEntries || []).length,
            samui_len: t2.originalTextLength,
            samui_entries: (t2.dictionaryEntries || []).length
        }});
    }})();
    """
    shell_page.runJavaScript(js_import)
    QTimer.singleShot(3000, step2_settings_and_popup)

def step2_settings_and_popup():
    shell_page.runJavaScript("window.__AUDIT_OKURI__ || 'PENDING'", lambda r: print("OKURIGANA_RESULT:", r, flush=True))
    # Open Settings tab
    shell_page.runJavaScript("document.querySelector('[data-tab=\"settings\"]').click()")
    # Open Floating Popup for 寒い日でした (offset 0 -> 寒い)
    popup_view.load(QUrl(f"{BASE}/desktop/desktop-popup.html?query=%E5%AF%92%E3%81%84%E6%97%A5%E3%81%A7%E3%81%97%E3%81%9F&full=%E5%AF%92%E3%81%84%E6%97%A5%E3%81%A7%E3%81%97%E3%81%9F&offset=0&engine=MeikiOCR"))
    QTimer.singleShot(3000, step3_capture_settings_popup)

def step3_capture_settings_popup():
    print("--- STEP 3: Capturing Settings (with 1 dictionary enabled) & Floating Popup (寒い) ---", flush=True)
    shell_view.grab().save(str(OUT_DIR / "02_shell_settings.png"))
    popup_page.runJavaScript(
        "(async()=>{ const w=document.getElementById('popup-frame').contentWindow; const r=await w.chrome.runtime.sendMessage({action:'optionsGet', params:{optionsContext:{current:true}}}); const d=document.getElementById('popup-frame').contentDocument; console.error('DEBUG_POPUP_OPTS:', JSON.stringify({opts:r, dictEntriesHtml:d.getElementById('dictionary-entries')?.innerHTML?.slice(0,200), noDictHidden:d.getElementById('no-dictionaries')?.hidden})); })()",
        lambda r: print("POPUP_TEXT:", repr(r), flush=True)
    )
    popup_view.grab().save(str(OUT_DIR / "04_floating_popup_dict.png"))
    # Switch to Desktop OCR tab
    shell_page.runJavaScript("document.querySelector('[data-tab=\"ocr\"]').click()")
    QTimer.singleShot(800, step4_capture_ocr_and_dark)

def step4_capture_ocr_and_dark():
    print("--- STEP 4: Capturing Desktop OCR (Light) & Testing Dark Theme Sync ---", flush=True)
    shell_view.grab().save(str(OUT_DIR / "03_shell_ocr.png"))
    # Toggle Yomitan official popupTheme to 'dark' and verify live color palette sync!
    shell_page.runJavaScript("""
        chrome.runtime.sendMessage({
            action: 'modifySettings',
            params: {
                targets: [{action: 'set', path: 'general.popupTheme', value: 'dark', scope: 'profile', optionsContext: {index: 0, current: true}}],
                source: 'audit'
            }
        });
    """)
    QTimer.singleShot(1200, step5_capture_dark)

def step5_capture_dark():
    shell_view.grab().save(str(OUT_DIR / "05_shell_ocr_dark.png"))
    httpd.shutdown()
    print(f"AUDIT_PASS3_COMPLETE console_errors={len(console_errors)}", flush=True)
    app.quit()

QTimer.singleShot(3500, step1_import_dict)
app.exec()
