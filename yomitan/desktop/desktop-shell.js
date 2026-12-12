/*
 * YomiTanDesktop Shell Controller (v2.0.0 — Tier 0/1/2 Hybrid Multi-Model Engine)
 */
import {log} from '../js/core/log.js';
import {WebExtension} from '../js/extension/web-extension.js';
import {Backend} from '../js/background/backend.js';

window.__YOMITAN_DESKTOP_BACKEND__ = true;

const pillBackend = document.getElementById('pill-backend');
const pillOcr = document.getElementById('pill-ocr');
const pillCompute = document.getElementById('pill-compute');
const frameSearch = document.getElementById('frame-search');
const frameSettings = document.getElementById('frame-settings');
const diagLog = document.getElementById('diag-log');

const meikiStatus = document.getElementById('meiki-status');
const computeProviderLabel = document.getElementById('compute-provider-label');
const hybridEnginesList = document.getElementById('hybrid-engines-list');
const meikiProgressWrap = document.getElementById('meiki-progress-wrap');
const meikiProgressFill = document.getElementById('meiki-progress-fill');
const meikiProgressText = document.getElementById('meiki-progress-text');
const btnInstallMeiki = document.getElementById('btn-install-meiki');
const btnTestPopup = document.getElementById('btn-test-popup');
const btnTestTts = document.getElementById('btn-test-tts');
const btnCheckAnki = document.getElementById('btn-check-anki');
const btnOpenWizard = document.getElementById('btn-open-wizard');
const ttsVoiceName = document.getElementById('tts-voice-name');
const ankiStatusInline = document.getElementById('anki-status-inline');
const yomiSyncSummary = document.getElementById('yomi-sync-summary');

const selOcrEngine = document.getElementById('sel-ocr-engine');
const selComputeMode = document.getElementById('sel-compute-mode');
const selScanHotkey = document.getElementById('sel-scan-hotkey');
const selManualHotkey = document.getElementById('sel-manual-hotkey');
const selMultilineHotkey = document.getElementById('sel-multiline-hotkey');
const chkNativeTextFirst = document.getElementById('chk-native-text-first');
const chkMediaSubBridge = document.getElementById('chk-media-sub-bridge');
const chkWindowCaptureFirst = document.getElementById('chk-window-capture-first');
const chkCloseToTray = document.getElementById('chk-close-to-tray');
const chkBlockEnglish = document.getElementById('chk-block-english');
const chkContextOkurigana = document.getElementById('chk-context-okurigana');
const chkRememberPopupPos = document.getElementById('chk-remember-popup-pos');
const chkScanRomaji = document.getElementById('chk-scan-romaji');

// Guided Setup Wizard elements
const wizardBackdrop = document.getElementById('setup-wizard-backdrop');
const btnWizardClose = document.getElementById('btn-wizard-close');
const btnWizBack = document.getElementById('btn-wiz-back');
const btnWizNext = document.getElementById('btn-wiz-next');
const btnWizFinish = document.getElementById('btn-wiz-finish');
const btnWizOpenDicts = document.getElementById('btn-wiz-open-dicts');
const btnWizCheckAnki = document.getElementById('btn-wiz-check-anki');
const wizScanHotkey = document.getElementById('wiz-scan-hotkey');
const wizComputeMode = document.getElementById('wiz-compute-mode');
const wizAnkiStatus = document.getElementById('wiz-anki-status');

const uiChannel = new BroadcastChannel('yomitan-desktop-ui-v2');
let backendInstance = null;
let yomitanScanLength = 10;
let yomitanTheme = 'light';
let wizardStep = 1;
let wizardAutoOpened = false;

function appendLog(line) {
    const ts = new Date().toLocaleTimeString();
    if (diagLog.textContent.startsWith('Waiting for')) { diagLog.textContent = ''; }
    diagLog.textContent += `[${ts}] ${line}\n`;
    diagLog.scrollTop = diagLog.scrollHeight;
}

function postNative(payload) {
    if (window.chrome && window.chrome.webview && typeof window.chrome.webview.postMessage === 'function') {
        window.chrome.webview.postMessage(JSON.stringify(payload));
        return true;
    }
    return false;
}

function resolveThemeName(rawTheme) {
    if (rawTheme === 'dark') { return 'dark'; }
    if (rawTheme === 'light') { return 'light'; }
    if (window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches) {
        return 'dark';
    }
    return 'light';
}

function applyTheme(theme) {
    yomitanTheme = resolveThemeName(theme);
    document.documentElement.dataset.theme = yomitanTheme;
    uiChannel.postMessage({ type: 'theme_changed', theme: yomitanTheme });
}

function mapYomitanModifierToDesktop(modStr) {
    const m = String(modStr || '').toLowerCase();
    if (m.includes('alt')) return 'Alt';
    if (m.includes('ctrl') || m.includes('control')) return 'Ctrl';
    if (m.includes('meta') || m.includes('win')) return 'Win';
    if (m.includes('shift')) return 'Shift';
    return null;
}

async function syncFromYomitanOptions() {
    try {
        const resp = await chrome.runtime.sendMessage({
            action: 'optionsGet',
            params: { optionsContext: { index: 0, current: true } }
        });
        const opts = (resp && resp.result) ? resp.result : resp;
        if (!opts || typeof opts !== 'object') { return; }

        const general = opts.general || {};
        const scanning = opts.scanning || {};

        const rawTheme = general.popupTheme || general.popupOuterTheme || 'light';
        applyTheme(rawTheme);

        if (typeof scanning.length === 'number' && scanning.length >= 1 && scanning.length <= 64) {
            yomitanScanLength = scanning.length;
        }

        let syncedMod = null;
        if (Array.isArray(scanning.inputs) && scanning.inputs.length > 0) {
            syncedMod = mapYomitanModifierToDesktop(scanning.inputs[0].include);
            // Do not overwrite custom Mouse Side Buttons or F-keys with Yomitan's keyboard-only modifier
            const curVal = selScanHotkey.value;
            const isCustomDesktopTrigger = curVal.startsWith('XButton') || curVal === 'MButton' || /^F\d+$/.test(curVal);
            if (syncedMod && !isCustomDesktopTrigger) { selScanHotkey.value = syncedMod; }
        }

        const popupW = (typeof general.popupWidth === 'number' && general.popupWidth >= 240) ? general.popupWidth : 520;
        const popupH = (typeof general.popupHeight === 'number' && general.popupHeight >= 180) ? general.popupHeight : 380;

        yomiSyncSummary.textContent = `Theme=${yomitanTheme}, ScanLen=${yomitanScanLength}, Popup=${popupW}×${popupH}, Trigger=${selScanHotkey.value}`;

        postNative({
            type: 'sync_yomitan_options',
            scanLength: yomitanScanLength,
            popupWidth: popupW,
            popupHeight: popupH,
            scanHotkey: selScanHotkey.value,
            theme: yomitanTheme
        });
        appendLog(`Synced Yomitan settings: ${yomiSyncSummary.textContent}`);
    } catch (e) {
        appendLog('Yomitan options sync note: ' + String(e && e.message ? e.message : e));
    }
}

function switchTab(tabName, optionalUrl) {
    for (const btn of document.querySelectorAll('.tab-btn')) {
        const active = btn.dataset.tab === tabName;
        btn.classList.toggle('active', active);
        btn.setAttribute('aria-selected', active ? 'true' : 'false');
    }
    for (const panel of document.querySelectorAll('.panel')) {
        panel.classList.toggle('active', panel.id === `panel-${tabName}`);
    }
    if (tabName === 'search' && frameSearch.src === 'about:blank') {
        frameSearch.src = optionalUrl || '/search.html';
    } else if (tabName === 'settings' && (frameSettings.src === 'about:blank' || optionalUrl)) {
        frameSettings.src = optionalUrl || '/settings.html';
    }
}

for (const btn of document.querySelectorAll('.tab-btn')) {
    btn.addEventListener('click', () => switchTab(btn.dataset.tab));
}

// Guided Setup Wizard Logic
function setWizardStep(step) {
    wizardStep = Math.max(1, Math.min(3, step));
    for (const el of document.querySelectorAll('.wiz-step')) {
        el.classList.toggle('active', Number(el.dataset.step) === wizardStep);
    }
    for (const pane of document.querySelectorAll('.wizard-pane')) {
        pane.classList.toggle('active', Number(pane.dataset.pane) === wizardStep);
    }
    btnWizBack.disabled = (wizardStep === 1);
    btnWizNext.hidden = (wizardStep === 3);
    btnWizFinish.hidden = (wizardStep !== 3);
}

function openWizard() {
    if (wizScanHotkey) wizScanHotkey.value = selScanHotkey.value;
    if (wizComputeMode && selComputeMode) wizComputeMode.value = selComputeMode.value;
    setWizardStep(1);
    if (wizardBackdrop) wizardBackdrop.hidden = false;
}

function closeWizard(markComplete) {
    if (wizardBackdrop) wizardBackdrop.hidden = true;
    if (markComplete) {
        if (wizScanHotkey) selScanHotkey.value = wizScanHotkey.value;
        if (wizComputeMode && selComputeMode) selComputeMode.value = wizComputeMode.value;
        postNative({
            type: 'complete_setup_wizard',
            scanHotkey: selScanHotkey.value,
            computeMode: selComputeMode ? selComputeMode.value : 'auto'
        });
        appendLog('Guided Setup Wizard completed and preferences saved.');
    }
}

if (btnOpenWizard) btnOpenWizard.addEventListener('click', openWizard);
if (btnWizardClose) btnWizardClose.addEventListener('click', () => closeWizard(true));
if (btnWizBack) btnWizBack.addEventListener('click', () => setWizardStep(wizardStep - 1));
if (btnWizNext) btnWizNext.addEventListener('click', () => setWizardStep(wizardStep + 1));
if (btnWizFinish) btnWizFinish.addEventListener('click', () => closeWizard(true));
if (btnWizOpenDicts) {
    btnWizOpenDicts.addEventListener('click', () => {
        closeWizard(false);
        switchTab('settings', '/settings.html#dictionaries');
    });
}
if (btnWizCheckAnki) {
    btnWizCheckAnki.addEventListener('click', () => {
        if (wizAnkiStatus) wizAnkiStatus.textContent = 'Checking 127.0.0.1:8765…';
        postNative({ type: 'check_anki_connect' });
    });
}
if (btnCheckAnki) {
    btnCheckAnki.addEventListener('click', () => {
        if (ankiStatusInline) ankiStatusInline.textContent = 'Checking 127.0.0.1:8765…';
        postNative({ type: 'check_anki_connect' });
    });
}

let shellAudioPlayer = null;
function playShellAudioDataUrl(dataUrl) {
    try {
        if (shellAudioPlayer) { shellAudioPlayer.pause(); }
        shellAudioPlayer = new Audio(dataUrl);
        shellAudioPlayer.play().catch(() => {});
    } catch (_) {}
}

window.addEventListener('message', (ev) => {
    const data = ev.data;
    if (data && data.type === 'yomi_iframe_play_audio') {
        postNative({ type: 'play_offline_tts', text: String(data.text || ''), reading: String(data.reading || '') });
    }
});

uiChannel.addEventListener('message', (ev) => {
    const data = ev.data;
    if (!data || typeof data !== 'object') return;
    if (data.type === 'switch_tab') {
        switchTab(data.tab, data.url);
    } else if (data.type === 'request_fonts_list') {
        postNative({ type: 'list_fonts' });
    } else if (data.type === 'desktop_save_font_prefs') {
        postNative({
            type: 'save_font_prefs',
            fontFamily: String(data.fontFamily || ''),
            applyFontAll: !!data.applyFontAll
        });
    }
});

chrome.runtime.onMessage.addListener((msg) => {
    if (msg && msg.action === 'applicationOptionsUpdated') {
        void syncFromYomitanOptions();
    }
});

async function resolveYomitanMatchSpan(fullLine, charOffset, requireFullMatch = false, katakanaFallback = '') {
    const off = Math.max(0, charOffset | 0);
    const slice = String(fullLine || '').slice(off, off + yomitanScanLength);
    if (!slice) { return { matchedLength: 0, matchedText: '', entryCount: 0, hasDictMatch: false }; }
    const candidates = [slice];
    if (requireFullMatch && katakanaFallback && katakanaFallback !== slice) {
        candidates.push(String(katakanaFallback));
    }
    for (const cand of candidates) {
        try {
            const resp = await chrome.runtime.sendMessage({
                action: 'termsFind',
                params: {
                    text: cand,
                    details: { matchType: 'exact', deinflect: true },
                    optionsContext: { index: 0, current: true }
                }
            });
            const result = (resp && resp.result) ? resp.result : resp;
            const entries = (result && Array.isArray(result.dictionaryEntries)) ? result.dictionaryEntries : [];
            if (result && entries.length > 0 && typeof result.originalTextLength === 'number' && result.originalTextLength > 0) {
                if (requireFullMatch && result.originalTextLength < cand.length) {
                    continue;
                }
                return {
                    matchedLength: result.originalTextLength,
                    matchedText: cand.slice(0, result.originalTextLength),
                    entryCount: entries.length,
                    hasDictMatch: true
                };
            }
        } catch (e) {
            appendLog('termsFind span check fallback: ' + String(e && e.message ? e.message : e));
        }
    }
    return { matchedLength: 0, matchedText: '', entryCount: 0, hasDictMatch: false };
}

function pushDesktopPrefs() {
    postNative({
        type: 'update_prefs',
        ocrEngine: selOcrEngine.value,
        computeMode: selComputeMode ? selComputeMode.value : 'auto',
        scanHotkey: selScanHotkey.value,
        manualHotkey: selManualHotkey.value,
        multilineHotkey: selMultilineHotkey ? selMultilineHotkey.value : 'Space',
        nativeTextFirst: chkNativeTextFirst ? chkNativeTextFirst.checked : true,
        mediaSubBridge: chkMediaSubBridge ? chkMediaSubBridge.checked : true,
        windowCaptureFirst: chkWindowCaptureFirst ? chkWindowCaptureFirst.checked : true,
        closeToTray: chkCloseToTray.checked,
        blockEnglish: chkBlockEnglish.checked,
        contextOkurigana: chkContextOkurigana.checked,
        rememberPopupPos: chkRememberPopupPos ? chkRememberPopupPos.checked : false,
        scanRomaji: chkScanRomaji ? chkScanRomaji.checked : false
    });
}

for (const el of [
    selOcrEngine, selComputeMode, selScanHotkey, selManualHotkey, selMultilineHotkey,
    chkNativeTextFirst, chkMediaSubBridge, chkWindowCaptureFirst,
    chkCloseToTray, chkBlockEnglish, chkContextOkurigana, chkRememberPopupPos, chkScanRomaji
]) {
    if (el) el.addEventListener('change', pushDesktopPrefs);
}

btnInstallMeiki.addEventListener('click', () => {
    btnInstallMeiki.disabled = true;
    meikiProgressWrap.hidden = false;
    meikiProgressFill.style.width = '5%';
    meikiProgressText.textContent = 'Verifying / repairing offline OCR pack…';
    appendLog('User requested offline OCR pack verify/repair.');
    postNative({ type: 'install_meiki_pack' });
});

btnTestPopup.addEventListener('click', () => {
    postNative({
        type: 'test_popup',
        fullLine: 'その日は、とても寒い日でした。おもちを買いましょう。',
        charOffset: 8
    });
    appendLog('Triggered floating popup test for 「寒い」.');
});

btnTestTts.addEventListener('click', () => {
    postNative({ type: 'play_offline_tts', text: '寒いですね', reading: 'さむいですね' });
    appendLog('Triggered offline Japanese SAPI TTS test.');
});

if (window.chrome && window.chrome.webview && typeof window.chrome.webview.addEventListener === 'function') {
    window.chrome.webview.addEventListener('message', async (ev) => {
        let msg = ev.data;
        if (typeof msg === 'string') {
            try { msg = JSON.parse(msg); } catch (_) { return; }
        }
        if (!msg || typeof msg !== 'object') { return; }

        if (msg.type === 'native_status') {
            const cnt = Number(msg.installedNeuralCount || 0);
            const mb = msg.modelsSizeMb || msg.meikiSizeMb || '0.0';
            const badges = [
                `PP-OCRv6: ${msg.ppocr6Ready ? 'Ready' : 'Missing'}`,
                `NDLOCR-Lite v2: ${msg.ndlocr2Ready ? 'Ready' : 'Missing'}`,
                `PP-OCRv4-Japan: ${msg.ppocrReady ? 'Ready' : 'Missing'}`,
                `MeikiOCR: ${msg.meikiReady ? 'Ready' : 'Missing'}`,
                `Manga-OCR INT8: ${msg.mangaReady ? 'Ready' : 'Missing'}`,
                `WinRT: Ready`
            ];
            if (hybridEnginesList) {
                hybridEnginesList.textContent = badges.join(' · ');
            }
            meikiStatus.textContent = (cnt > 0)
                ? `Hybrid Offline Ready (${cnt}/5 Neural Models + WinRT · ${mb} MB)`
                : (msg.meikiDetail || 'Models missing — place offline pack in data/models');
            pillOcr.textContent = (cnt >= 5)
                ? 'OCR: Hybrid 6-Model Ready'
                : (cnt > 0 ? `OCR: Hybrid (${cnt}+1) Ready` : 'OCR: WinRT Only');
            pillOcr.className = 'pill ' + (cnt >= 1 ? 'pill-ok' : 'pill-warn');

            const provider = msg.computeProvider || 'CPU (0 MB VRAM)';
            if (computeProviderLabel) computeProviderLabel.textContent = provider;
            if (pillCompute) {
                pillCompute.textContent = `Compute: ${provider}`;
                pillCompute.className = 'pill ' + (provider.includes('DirectML') ? 'pill-ok' : 'pill-info');
            }

            ttsVoiceName.textContent = msg.ttsVoice || 'No Japanese SAPI voice detected';
            if (msg.prefs) {
                if (msg.prefs.ocrEngine) selOcrEngine.value = msg.prefs.ocrEngine;
                if (msg.prefs.computeMode && selComputeMode) selComputeMode.value = msg.prefs.computeMode;
                if (msg.prefs.scanHotkey) selScanHotkey.value = msg.prefs.scanHotkey;
                if (msg.prefs.manualHotkey) selManualHotkey.value = msg.prefs.manualHotkey;
                if (msg.prefs.multilineHotkey && selMultilineHotkey) selMultilineHotkey.value = msg.prefs.multilineHotkey;
                if (typeof msg.prefs.nativeTextFirst === 'boolean' && chkNativeTextFirst) chkNativeTextFirst.checked = msg.prefs.nativeTextFirst;
                if (typeof msg.prefs.mediaSubBridge === 'boolean' && chkMediaSubBridge) chkMediaSubBridge.checked = msg.prefs.mediaSubBridge;
                if (typeof msg.prefs.windowCaptureFirst === 'boolean' && chkWindowCaptureFirst) chkWindowCaptureFirst.checked = msg.prefs.windowCaptureFirst;
                if (typeof msg.prefs.closeToTray === 'boolean') chkCloseToTray.checked = msg.prefs.closeToTray;
                if (typeof msg.prefs.blockEnglish === 'boolean') chkBlockEnglish.checked = msg.prefs.blockEnglish;
                if (typeof msg.prefs.contextOkurigana === 'boolean') chkContextOkurigana.checked = msg.prefs.contextOkurigana;
                if (typeof msg.prefs.rememberPopupPos === 'boolean' && chkRememberPopupPos) chkRememberPopupPos.checked = msg.prefs.rememberPopupPos;
                if (typeof msg.prefs.scanRomaji === 'boolean' && chkScanRomaji) chkScanRomaji.checked = msg.prefs.scanRomaji;

                if (msg.prefs.setupCompleted === false && !wizardAutoOpened) {
                    wizardAutoOpened = true;
                    openWizard();
                }
            }
            appendLog(`Native bridge ready (v2.0.0). Hybrid neural=${cnt}/5 (${mb} MB), Compute="${provider}", TTS="${msg.ttsVoice || 'none'}"`);
        } else if (msg.type === 'anki_status') {
            const label = msg.detail || (msg.connected ? 'Connected' : 'Not reachable');
            if (wizAnkiStatus) wizAnkiStatus.textContent = label;
            if (ankiStatusInline) ankiStatusInline.textContent = label;
            appendLog(`AnkiConnect check: ${label}`);
        } else if (msg.type === 'meiki_progress') {
            meikiProgressWrap.hidden = false;
            const pct = Math.max(0, Math.min(100, Math.round((msg.progress || 0) * 100)));
            meikiProgressFill.style.width = `${pct}%`;
            meikiProgressText.textContent = msg.message || `${pct}%`;
            if (msg.done) {
                btnInstallMeiki.disabled = false;
                postNative({ type: 'shell_ready' });
            }
        } else if (msg.type === 'fonts_list') {
            const cfg = {
                fonts: Array.isArray(msg.fonts) ? msg.fonts : [],
                selectedFont: String(msg.selectedFont || ''),
                applyAll: !!msg.applyAll
            };
            try { localStorage.setItem('yomitan_desktop_font_cfg', JSON.stringify(cfg)); } catch (_) {}
            if (typeof window.__YOMITAN_APPLY_DESKTOP_FONT__ === 'function') {
                window.__YOMITAN_APPLY_DESKTOP_FONT__(cfg);
            }
            uiChannel.postMessage({ type: 'fonts_list_updated', fonts: cfg.fonts, selectedFont: cfg.selectedFont, applyAll: cfg.applyAll });
            uiChannel.postMessage({ type: 'font_config_changed', config: cfg });
        } else if (msg.type === 'resolve_word_span') {
            const span = await resolveYomitanMatchSpan(msg.fullLine, msg.charOffset, !!msg.requireFullMatch, msg.katakanaFallback || '');
            postNative({
                type: 'word_span_resolved',
                requestId: msg.requestId,
                hasDictMatch: span.hasDictMatch,
                matchedLength: span.matchedLength,
                matchedText: span.matchedText,
                entryCount: span.entryCount
            });
        } else if (msg.type === 'play_audio_data' && msg.dataUrl) {
            playShellAudioDataUrl(msg.dataUrl);
        } else if (msg.type === 'diag_log') {
            appendLog(msg.line || '');
        }
    });
}

async function bootYomitanBackend() {
    try {
        const webExtension = new WebExtension();
        log.configure(webExtension.extensionName);
        backendInstance = new Backend(webExtension);
        await backendInstance.prepare();
        window.__YOMITAN_BACKEND_INSTANCE__ = backendInstance;
        pillBackend.textContent = 'Backend: Yomitan 26.11.10.0 Ready';
        pillBackend.className = 'pill pill-ok';
        appendLog('100% official Yomitan Backend initialized (in-window DictionaryDatabase + Translator).');

        await syncFromYomitanOptions();

        frameSearch.src = '/search.html';
        postNative({ type: 'shell_ready' });
    } catch (err) {
        pillBackend.textContent = 'Backend: Error';
        pillBackend.className = 'pill pill-err';
        appendLog('Backend boot error: ' + String(err && err.stack ? err.stack : err));
        console.error(err);
    }
}

void bootYomitanBackend();
