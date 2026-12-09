(() => {
    'use strict';
    const dragBar = document.getElementById('drag-bar');
    const ocrBadge = document.getElementById('ocr-badge');
    const btnBack = document.getElementById('btn-nav-back');
    const btnFwd = document.getElementById('btn-nav-fwd');
    const btnClose = document.getElementById('btn-close-popup');
    const recBar = document.getElementById('recognized-bar');
    const recTextEl = document.getElementById('recognized-text');
    const btnSpeakRec = document.getElementById('btn-speak-rec');
    const btnTranslateRec = document.getElementById('btn-translate-rec');
    const transResultEl = document.getElementById('translation-result');
    const popupFrame = document.getElementById('popup-frame');
    const uiChannel = new BroadcastChannel('yomitan-desktop-ui-v2');

    let frameReady = false;
    let pendingLookup = null;
    let lastQuery = '';
    let lastFullLine = '';
    let audioPlayer = null;

    function postNative(payload) {
        if (window.chrome && window.chrome.webview && typeof window.chrome.webview.postMessage === 'function') {
            window.chrome.webview.postMessage(JSON.stringify(payload));
        }
    }

    function applyProportionalZoom() {
        const scale = Math.max(0.75, Math.min(1.85, window.innerWidth / 500));
        document.documentElement.style.setProperty('--popup-scale', String(scale));
        try {
            const doc = popupFrame.contentDocument;
            if (doc && doc.documentElement) {
                doc.documentElement.style.zoom = String(scale);
            }
        } catch (_) {}
    }

    if (typeof ResizeObserver !== 'undefined') {
        new ResizeObserver(() => applyProportionalZoom()).observe(document.documentElement);
    }
    window.addEventListener('resize', applyProportionalZoom);

    // Wire all 8 always-on-top edge/corner resize handles directly to Win32 native resize
    for (const handle of document.querySelectorAll('.resize-handle')) {
        handle.addEventListener('mousedown', (ev) => {
            if (ev.button !== 0) { return; }
            ev.preventDefault();
            ev.stopPropagation();
            const dir = handle.dataset.dir || 'se';
            postNative({ type: 'start_window_resize', dir });
        });
    }

    uiChannel.addEventListener('message', (ev) => {
        if (ev.data && ev.data.type === 'theme_changed' && ev.data.theme) {
            document.documentElement.dataset.theme = ev.data.theme;
        }
    });

    // Forward audio clicks from child search.html iframe to C++23 host!
    window.addEventListener('message', (ev) => {
        const data = ev.data;
        if (!data || typeof data !== 'object') { return; }
        if (data.type === 'yomi_iframe_play_audio') {
            postNative({
                type: 'play_offline_tts',
                text: String(data.text || ''),
                reading: String(data.reading || data.text || '')
            });
        }
    });

    dragBar.addEventListener('mousedown', (ev) => {
        if (ev.button !== 0 || ev.target.closest('button')) { return; }
        ev.preventDefault();
        postNative({ type: 'start_window_drag' });
    });

    // Icon-only Back & Forward buttons inside popup window
    btnBack.addEventListener('click', () => {
        try { popupFrame.contentWindow.history.back(); } catch (_) {}
    });
    btnFwd.addEventListener('click', () => {
        try { popupFrame.contentWindow.history.forward(); } catch (_) {}
    });

    btnClose.addEventListener('click', () => {
        postNative({ type: 'hide_popup' });
    });

    btnSpeakRec.addEventListener('click', () => {
        const txt = (lastQuery || lastFullLine || '').trim();
        if (txt) {
            postNative({ type: 'play_offline_tts', text: txt, reading: txt });
        }
    });

    btnTranslateRec.addEventListener('click', () => {
        const txt = (lastFullLine || lastQuery || '').trim();
        if (!txt) { return; }
        transResultEl.hidden = false;
        transResultEl.textContent = 'Translating…';
        postNative({ type: 'translate_text', text: txt });
    });

    window.addEventListener('keydown', (ev) => {
        if (ev.key === 'Escape') {
            postNative({ type: 'hide_popup' });
        }
    });

    function extractSpokenFromEntry(btn) {
        const scope = btn.closest('.headword') || btn.closest('.entry') || btn.parentElement;
        if (!scope) { return { term: lastQuery, reading: lastQuery }; }

        const readingEl = scope.querySelector('.headword-reading');
        let readingText = readingEl ? readingEl.textContent.trim() : '';

        // Yomitan 26.11 often puts furigana readings inside <ruby><rt>...</rt></ruby> inside .headword-term
        const termEl = scope.querySelector('.headword-term');
        let termText = '';
        if (termEl) {
            if (!readingText) {
                const rts = Array.from(termEl.querySelectorAll('rt')).map((n) => n.textContent.trim()).filter(Boolean);
                if (rts.length > 0) { readingText = rts.join(''); }
            }
            const clone = termEl.cloneNode(true);
            for (const rt of clone.querySelectorAll('rt, rp')) { rt.remove(); }
            termText = clone.textContent.trim();
        }
        const finalTerm = termText || readingText || lastQuery;
        const finalReading = readingText || finalTerm;
        return { term: finalTerm, reading: finalReading };
    }

    function wireIframeHooks() {
        try {
            const doc = popupFrame.contentDocument;
            if (!doc || !doc.head) return;
            let st = doc.getElementById('yomi-desktop-popup-mode-css');
            if (!st) {
                st = doc.createElement('style');
                st.id = 'yomi-desktop-popup-mode-css';
                st.textContent = '.search-header { display: none !important; } .content-body { padding-top: 2px !important; }';
                doc.head.appendChild(st);
            }
            // Direct capture-phase audio interceptor inside popup iframe (guarantees Yomitan speaker icon ALWAYS plays!)
            if (!doc.__yomiAudioWired) {
                doc.__yomiAudioWired = true;
                doc.addEventListener('click', (ev) => {
                    const btn = ev.target && ev.target.closest
                        ? ev.target.closest('button[data-action="play-audio"], .action-button[data-action="play-audio"]')
                        : null;
                    if (!btn) { return; }
                    ev.preventDefault();
                    ev.stopPropagation();
                    ev.stopImmediatePropagation();
                    const { term, reading } = extractSpokenFromEntry(btn);
                    if (term || reading) {
                        postNative({ type: 'play_offline_tts', text: term, reading });
                    }
                }, true);
            }
            applyProportionalZoom();
        } catch (_) {}
    }

    function applyHotLookup(query) {
        try {
            const doc = popupFrame.contentDocument;
            if (!doc) return false;
            const input = doc.getElementById('search-textbox');
            const btn = doc.getElementById('search-button');
            if (!input) return false;
            input.value = query;
            input.dispatchEvent(new Event('input', { bubbles: true }));
            if (btn) {
                btn.click();
            } else {
                input.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true }));
            }
            wireIframeHooks();
            return true;
        } catch (_) {
            return false;
        }
    }

    popupFrame.addEventListener('load', () => {
        wireIframeHooks();
        frameReady = true;
        if (pendingLookup) {
            const next = pendingLookup;
            pendingLookup = null;
            if (!applyHotLookup(next.query)) {
                const params = new URLSearchParams();
                params.set('type', 'terms');
                params.set('query', next.query);
                params.set('wildcards', 'off');
                popupFrame.src = `/search.html?${params.toString()}`;
            }
        }
    });

    popupFrame.src = '/search.html?wildcards=off';

    function showLookup(msg) {
        if (msg.engine) { ocrBadge.textContent = msg.engine; }
        if (msg.theme) { document.documentElement.dataset.theme = msg.theme; }
        const query = String(msg.query || '').trim();
        const full = String(msg.full || query).trim();
        if (!query) { return; }

        lastFullLine = full;
        recBar.hidden = false;
        recTextEl.textContent = (full && full !== query) ? `${query}  ｜  ${full}` : query;
        recTextEl.title = full || query;
        transResultEl.hidden = true;
        transResultEl.textContent = '';

        if (query === lastQuery && frameReady) { return; }
        lastQuery = query;

        if (frameReady && applyHotLookup(query)) {
            return;
        }
        pendingLookup = { query };
    }

    window.__yomitanDesktopShowLookup = showLookup;

    if (window.chrome && window.chrome.webview && typeof window.chrome.webview.addEventListener === 'function') {
        window.chrome.webview.addEventListener('message', (ev) => {
            let msg = ev.data;
            if (typeof msg === 'string') {
                try { msg = JSON.parse(msg); } catch (_) { return; }
            }
            if (!msg || typeof msg !== 'object') { return; }
            if (msg.type === 'show_lookup') {
                showLookup(msg);
            } else if (msg.type === 'theme_changed' && msg.theme) {
                document.documentElement.dataset.theme = msg.theme;
            } else if (msg.type === 'play_audio_data' && msg.dataUrl) {
                try {
                    if (audioPlayer) { audioPlayer.pause(); }
                    audioPlayer = new Audio(msg.dataUrl);
                    void audioPlayer.play();
                } catch (_) {}
            } else if (msg.type === 'translation_result') {
                transResultEl.hidden = false;
                transResultEl.textContent = msg.ok
                    ? String(msg.translated || msg.translation || '')
                    : ('Translation unavailable: ' + String(msg.error || 'Offline'));
            }
        });
    }

    const initParams = new URLSearchParams(location.search);
    if (initParams.get('query')) {
        showLookup({
            query: initParams.get('query'),
            full: initParams.get('full') || initParams.get('query'),
            fullOffset: Number(initParams.get('full-offset') || '0'),
            engine: initParams.get('engine') || 'Hybrid'
        });
    }
})();
