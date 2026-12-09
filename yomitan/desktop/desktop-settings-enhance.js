/*
 * YomiTanDesktop Settings Enhancer:
 * 1. Scans <app>/fonts/ directory via native bridge and turns Appearance -> Font family
 *    into a clean native-styled font selector + separate native-styled row for
 *    "Apply selected font to the entire application".
 * 2. Hides browser-extension-only settings irrelevant to a native Windows desktop app
 *    (non-destructively via CSS so official Yomitan JS controllers never throw).
 */
(() => {
    'use strict';

    const uiChannel = new BroadcastChannel('yomitan-desktop-ui-v2');

    // 1. Non-destructively hide browser-only settings irrelevant to a desktop app
    const BROWSER_ONLY_LABELS = [
        'welcome guide',
        'Lookup in Yomitan',
        'Persistent storage',
        'Scan using middle mouse button',
        'Scan without mouse move',
        'Select matched text',
        'Layout-aware scanning',
        'Deep content scanning',
        'Normalize CSS zoom',
        'Configure input action prevention',
        'Hide popup on cursor exit',
        'Swipe threshold',
        'Display mode',
        'Configure native keyboard shortcuts',
        'Configure Yomitan Permissions'
    ];

    function hideBrowserOnlySettings() {
        for (const a of document.querySelectorAll('a[href="#security"], [data-href="#security"]')) {
            const wrap = a.closest('.sidebar-button-container') || a.closest('.sidebar-button') || a;
            wrap.style.setProperty('display', 'none', 'important');
            a.style.setProperty('display', 'none', 'important');
        }
        const secHeading = document.getElementById('security');
        if (secHeading) {
            const hc = secHeading.closest('.heading-container');
            if (hc) {
                hc.style.setProperty('display', 'none', 'important');
                if (hc.nextElementSibling && hc.nextElementSibling.classList.contains('settings-group')) {
                    hc.nextElementSibling.style.setProperty('display', 'none', 'important');
                }
            }
        }

        for (const labelEl of document.querySelectorAll('.settings-item-label')) {
            const txt = (labelEl.textContent || '').trim();
            if (BROWSER_ONLY_LABELS.some((k) => txt.includes(k))) {
                const item = labelEl.closest('.settings-item');
                if (item) {
                    item.style.setProperty('display', 'none', 'important');
                    item.dataset.desktopHidden = 'true';
                }
            }
        }
    }

    // 2. Enhance Appearance -> Font family with fonts/ scanner & dedicated native App-Wide row
    function getStoredFontCfg() {
        try {
            return JSON.parse(localStorage.getItem('yomitan_desktop_font_cfg') || '{}');
        } catch (_) {
            return {};
        }
    }

    function saveAndBroadcastFontCfg(cfg) {
        try {
            localStorage.setItem('yomitan_desktop_font_cfg', JSON.stringify(cfg));
        } catch (_) {}
        uiChannel.postMessage({ type: 'font_config_changed', config: cfg });
        if (typeof window.__YOMITAN_APPLY_DESKTOP_FONT__ === 'function') {
            window.__YOMITAN_APPLY_DESKTOP_FONT__(cfg);
        }
        uiChannel.postMessage({
            type: 'desktop_save_font_prefs',
            fontFamily: cfg.selectedFont || '',
            applyFontAll: !!cfg.applyAll
        });
    }

    function enhanceFontFamilySetting() {
        const fontInput = document.querySelector('input[data-setting="general.fontFamily"]');
        if (!fontInput || document.getElementById('desktop-font-select')) return;

        const group = fontInput.closest('.settings-item-group') || fontInput.parentElement;
        const item = fontInput.closest('.settings-item');

        if (item) {
            item.classList.remove('advanced-only');
            item.style.removeProperty('display');
            const desc = item.querySelector('.settings-item-description');
            if (desc) {
                const hintSpan = document.createElement('span');
                hintSpan.id = 'desktop-font-hint';
                hintSpan.style.cssText = 'display:block; margin-top:2px; opacity:0.8;';
                hintSpan.textContent = 'Scans the fonts/ folder inside the application directory.';
                desc.appendChild(hintSpan);
            }
        }

        // Hide the raw text input visually (keep it in DOM for Yomitan settings sync!)
        fontInput.style.display = 'none';

        const rowControls = document.createElement('div');
        rowControls.style.cssText = 'display:flex; align-items:center; gap:6px;';

        const sel = document.createElement('select');
        sel.id = 'desktop-font-select';
        sel.style.cssText = 'min-width:190px; max-width:250px;';

        const btnRefresh = document.createElement('button');
        btnRefresh.type = 'button';
        btnRefresh.id = 'desktop-font-refresh';
        btnRefresh.className = 'low-emphasis';
        btnRefresh.textContent = '↻';
        btnRefresh.title = 'Rescan fonts/ folder';
        btnRefresh.style.cssText = 'min-width:30px; padding:4px 8px;';

        rowControls.appendChild(sel);
        rowControls.appendChild(btnRefresh);
        group.appendChild(rowControls);

        // Create a dedicated native-styled settings-item row right below Font family for "Apply to entire application"
        const appWideItem = document.createElement('div');
        appWideItem.className = 'settings-item';
        appWideItem.id = 'desktop-font-apply-all-row';
        appWideItem.innerHTML = `
            <div class="settings-item-inner">
                <div class="settings-item-left">
                    <div class="settings-item-label">Apply selected font to the entire application</div>
                    <div class="settings-item-description">Use the selected font across all windows, settings, search, and pop-ups.</div>
                </div>
                <div class="settings-item-right">
                    <label class="toggle">
                        <input type="checkbox" id="desktop-font-apply-all">
                        <span class="toggle-body"><span class="toggle-track"></span><span class="toggle-knob"></span></span>
                    </label>
                </div>
            </div>
        `;
        if (item && item.parentElement) {
            item.parentElement.insertBefore(appWideItem, item.nextSibling);
        }

        const chkAll = document.getElementById('desktop-font-apply-all');
        const hint = document.getElementById('desktop-font-hint');
        let scannedFonts = [];

        function populateDropdown(fontsList, currentVal) {
            scannedFonts = Array.isArray(fontsList) ? fontsList : [];
            const prev = currentVal !== undefined ? currentVal : (fontInput.value || getStoredFontCfg().selectedFont || '');
            sel.innerHTML = '';

            const optDef = document.createElement('option');
            optDef.value = '';
            optDef.textContent = 'Default System Font';
            sel.appendChild(optDef);

            for (const f of scannedFonts) {
                const o = document.createElement('option');
                o.value = f.family;
                o.textContent = f.family;
                sel.appendChild(o);
            }

            if (prev && scannedFonts.some((f) => f.family === prev)) {
                sel.value = prev;
            } else {
                sel.value = '';
            }

            if (hint) {
                hint.textContent = scannedFonts.length > 0
                    ? `${scannedFonts.length} font(s) found in fonts/ folder.`
                    : 'Drop .ttf / .otf / .woff2 files into fonts/ and click ↻.';
            }
        }

        function commitFontChange(newFamily) {
            fontInput.value = newFamily;
            fontInput.dispatchEvent(new Event('input', { bubbles: true }));
            fontInput.dispatchEvent(new Event('change', { bubbles: true }));
            saveAndBroadcastFontCfg({
                fonts: scannedFonts,
                selectedFont: newFamily,
                applyAll: chkAll ? chkAll.checked : false
            });
        }

        sel.addEventListener('change', () => commitFontChange(sel.value));
        if (chkAll) {
            chkAll.addEventListener('change', () => {
                saveAndBroadcastFontCfg({
                    fonts: scannedFonts,
                    selectedFont: sel.value || fontInput.value.trim(),
                    applyAll: chkAll.checked
                });
            });
        }
        btnRefresh.addEventListener('click', () => {
            if (hint) hint.textContent = 'Rescanning fonts/ folder…';
            uiChannel.postMessage({ type: 'request_fonts_list' });
        });

        const stored = getStoredFontCfg();
        if (chkAll) chkAll.checked = !!stored.applyAll;
        populateDropdown(stored.fonts || [], stored.selectedFont || fontInput.value);

        uiChannel.addEventListener('message', (ev) => {
            const data = ev.data;
            if (!data || typeof data !== 'object') return;
            if (data.type === 'fonts_list_updated' && Array.isArray(data.fonts)) {
                const cur = getStoredFontCfg();
                if (typeof data.applyAll === 'boolean' && chkAll) chkAll.checked = data.applyAll;
                const chosen = (typeof data.selectedFont === 'string' && data.selectedFont.length > 0)
                    ? data.selectedFont
                    : (fontInput.value || cur.selectedFont || '');
                populateDropdown(data.fonts, chosen);
            }
        });

        uiChannel.postMessage({ type: 'request_fonts_list' });
    }

    function init() {
        hideBrowserOnlySettings();
        enhanceFontFamilySetting();
    }

    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', init);
    } else {
        init();
    }
})();
