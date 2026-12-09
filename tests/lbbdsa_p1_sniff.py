import os, sys, io, json, base64, zipfile, threading, http.server, socketserver
from pathlib import Path
from PyQt6.QtCore import QUrl, QTimer
from PyQt6.QtWidgets import QApplication
from PyQt6.QtWebEngineWidgets import QWebEngineView
from PyQt6.QtWebEngineCore import QWebEnginePage, QWebEngineProfile, QWebEngineScript

WS = Path("/working_dir/c_75d4f879fa05c2b4/artifacts/file_generation/ttl=63d/intermediate/YomiTanDesktop_WebSample")
YOMI_DIR = WS / "yomitan"
OUT_DIR = WS / "tests/lbbdsa_p1"
OUT_DIR.mkdir(parents=True, exist_ok=True)
SHIM_JS = (YOMI_DIR / "desktop/yomitan-desktop-shim.js").read_text("utf-8")

class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=str(YOMI_DIR), **kwargs)
    def log_message(self, fmt, *args):
        pass

httpd = socketserver.TCPServer(("127.0.0.1", 0), QuietHandler)
port = httpd.server_address[1]
threading.Thread(target=httpd.serve_forever, daemon=True).start()
BASE = f"http://127.0.0.1:{port}"

app = QApplication(sys.argv)
profile = QWebEngineProfile("lbbdsa_p1", app)
profile.setPersistentCookiesPolicy(QWebEngineProfile.PersistentCookiesPolicy.NoPersistentCookies)

script = QWebEngineScript()
script.setName("yomitan_shim")
script.setSourceCode(SHIM_JS)
script.setInjectionPoint(QWebEngineScript.InjectionPoint.DocumentCreation)
script.setWorldId(QWebEngineScript.ScriptWorldId.MainWorld)
script.setRunsOnSubFrames(True)
profile.scripts().insert(script)

errors = []
class SniffPage(QWebEnginePage):
    def __init__(self, tag, prof, parent=None):
        super().__init__(prof, parent)
        self.tag = tag
    def javaScriptConsoleMessage(self, level, msg, line, src):
        if int(level.value) >= 2:
            e = f"[{self.tag}][ERR][{src}:{line}] {msg}"
            errors.append(e)
            print(e, flush=True)

shell = QWebEngineView()
sp = SniffPage("SHELL", profile, shell)
shell.setPage(sp)
shell.resize(1280, 820)
shell.show()
shell.load(QUrl(f"{BASE}/desktop/desktop-shell.html"))

def step1():
    # Open Settings tab
    sp.runJavaScript("document.querySelector('[data-tab=\"settings\"]').click()")
    QTimer.singleShot(2500, step2_modals)

def step2_modals():
    # Capture Settings top
    shell.grab().save(str(OUT_DIR / "p1_01_settings_top.png"))
    # Open Recommended Dictionaries modal inside frame-settings
    sp.runJavaScript("""
        var doc = document.getElementById('frame-settings').contentDocument;
        var btn = doc.querySelector('[data-modal-action="show,recommended-dictionaries"]');
        if (btn) btn.click();
    """)
    QTimer.singleShot(1200, step3_recommended)

def step3_recommended():
    shell.grab().save(str(OUT_DIR / "p1_02_recommended_modal.png"))
    sp.runJavaScript("""
        var doc = document.getElementById('frame-settings').contentDocument;
        var items = doc.querySelectorAll('#recommended-term-dictionaries .recommended-dictionary-list button').length;
        var closeBtn = doc.querySelector('#recommended-dictionaries-modal [data-modal-action="hide"]');
        if (closeBtn) closeBtn.click();
        JSON.stringify({recommendedButtons: items});
    """, lambda r: print("SNIFF_RECOMMENDED:", r, flush=True))
    # Scroll to Backup section in Settings
    QTimer.singleShot(600, step4_backup)

def step4_backup():
    sp.runJavaScript("""
        var doc = document.getElementById('frame-settings').contentDocument;
        var el = doc.querySelector('#backup');
        if (el) el.scrollIntoView();
    """)
    QTimer.singleShot(600, step5_backup_shot)

def step5_backup_shot():
    shell.grab().save(str(OUT_DIR / "p1_03_settings_backup.png"))
    # Test Dexie.import with a valid Yomitan Backup DB JSON inside settings iframe!
    sp.runJavaScript("""
        (async () => {
            try {
                const win = document.getElementById('frame-settings').contentWindow;
                var doc = document.getElementById('frame-settings').contentDocument;
                const sampleDbJson = JSON.stringify({
                    formatName: "dexie",
                    formatVersion: 1,
                    data: {
                        databaseName: "dict",
                        databaseVersion: 4,
                        tables: [
                            {name: "dictionaries", schema: "++id,title", rowCount: 1},
                            {name: "terms", schema: "++id,expression,reading,sequence,dictionary", rowCount: 1},
                            {name: "termMeta", schema: "++id,expression,dictionary", rowCount: 0},
                            {name: "kanji", schema: "++id,character,dictionary", rowCount: 0},
                            {name: "kanjiMeta", schema: "++id,character,dictionary", rowCount: 0},
                            {name: "tagMeta", schema: "++id,name,dictionary", rowCount: 0},
                            {name: "media", schema: "++id,dictionary,path", rowCount: 0}
                        ],
                        data: [
                            {tableName: "dictionaries", inbound: true, rows: [{id: 1, title: "JSON-Imported-Dict", revision: "1.0", version: 3, sequenced: true}]},
                            {tableName: "terms", inbound: true, rows: [{id: 1, expression: "寒い", reading: "さむい", definitionTags: "adj-i", rules: "adj-i", score: 100, glossary: ["cold"], sequence: 1, termTags: "", dictionary: "JSON-Imported-Dict"}]},
                            {tableName: "termMeta", inbound: true, rows: []},
                            {tableName: "kanji", inbound: true, rows: []},
                            {tableName: "kanjiMeta", inbound: true, rows: []},
                            {tableName: "tagMeta", inbound: true, rows: []},
                            {tableName: "media", inbound: true, rows: []}
                        ]
                    }
                });
                const file = new win.File([sampleDbJson], "yomitan-dictionaries.json", {type: "application/json"});
                const dt = new win.DataTransfer();
                dt.items.add(file);
                const inp = doc.querySelector('#settings-import-db');
                inp.files = dt.files;
                inp.dispatchEvent(new win.Event('change', {bubbles: true}));
            } catch (e) {
                console.error("SNIFF_JSON_IMPORT_THROW:", e.stack || e);
            }
        })();
    """)
    QTimer.singleShot(2500, step6_after_json_import)

def step6_after_json_import():
    sp.runJavaScript("""
        var doc = document.getElementById('frame-settings').contentDocument;
        JSON.stringify({
            progress: doc.querySelector('#db-ops-progress-report')?.textContent || '',
            err: doc.querySelector('#db-ops-error-report')?.textContent || ''
        });
    """, lambda r: print("SNIFF_JSON_IMPORT_STATUS:", r, flush=True))
    shell.grab().save(str(OUT_DIR / "p1_04_after_json_import.png"))
    httpd.shutdown()
    print(f"PHASE1_SNIFF_DONE errors={len(errors)}", flush=True)
    app.quit()

QTimer.singleShot(3500, step1)
app.exec()
