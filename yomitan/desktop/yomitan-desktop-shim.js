/*
 * YomiTanDesktop WebView2 Extension API Shim (v2)
 * Runs 100% unmodified official Yomitan (26.11.10.0) natively inside embedded WebView2:
 * - Omits chrome.offscreen so Yomitan Backend runs DictionaryDatabase & Translator directly in-window
 * - Routes chrome.runtime.sendMessage AND chrome.tabs.sendMessage across BroadcastChannel
 *   so applicationBackendReady, applicationOptionsUpdated, and applicationDatabaseUpdated
 *   deliver instantly to search.html, settings.html, and popup.html!
 */
(() => {
    'use strict';
    if (window.__YOMITAN_DESKTOP_SHIM_INSTALLED__) { return; }
    window.__YOMITAN_DESKTOP_SHIM_INSTALLED__ = true;

    if (location.protocol === 'about:') { return; }

    const EXT_ORIGIN = location.origin;
    const EXT_ID = 'yomitan-desktop-native';
    const RPC_CHANNEL_NAME = 'yomitan-desktop-rpc-v2';
    const UI_CHANNEL_NAME = 'yomitan-desktop-ui-v2';

    let rpcChannel = null;
    let uiChannel = null;
    try {
        rpcChannel = new BroadcastChannel(RPC_CHANNEL_NAME);
        uiChannel = new BroadcastChannel(UI_CHANNEL_NAME);
    } catch (_) {
        rpcChannel = { postMessage() {}, addEventListener() {} };
        uiChannel = { postMessage() {}, addEventListener() {} };
    }

    const nativeWebView = (window.chrome && window.chrome.webview) ? window.chrome.webview : null;

    const manifestData = {
        "manifest_version": 3,
        "name": "Yomitan Popup Dictionary",
        "version": "26.11.10.0",
        "description": "Popup dictionary for language learning",
        "author": {
            "email": "themoeway@googlegroups.com"
        },
        "icons": {
            "16": "images/icon16.png",
            "19": "images/icon19.png",
            "32": "images/icon32.png",
            "38": "images/icon38.png",
            "48": "images/icon48.png",
            "64": "images/icon64.png",
            "128": "images/icon128.png"
        },
        "action": {
            "default_icon": {
                "16": "images/icon16.png",
                "19": "images/icon19.png",
                "32": "images/icon32.png",
                "38": "images/icon38.png",
                "48": "images/icon48.png",
                "64": "images/icon64.png",
                "128": "images/icon128.png"
            },
            "default_title": "Yomitan",
            "default_popup": "action-popup.html"
        },
        "background": {
            "service_worker": "sw.js",
            "type": "module"
        },
        "omnibox": {
            "keyword": "yomi"
        },
        "content_scripts": [
            {
                "run_at": "document_idle",
                "matches": [
                    "http://*/*",
                    "https://*/*",
                    "file://*/*"
                ],
                "match_about_blank": true,
                "match_origin_as_fallback": true,
                "all_frames": true,
                "js": [
                    "js/app/content-script-wrapper.js"
                ]
            }
        ],
        "minimum_chrome_version": "102.0.0.0",
        "options_ui": {
            "page": "settings.html",
            "open_in_tab": true
        },
        "sandbox": {
            "pages": [
                "template-renderer.html"
            ]
        },
        "permissions": [
            "storage",
            "clipboardWrite",
            "unlimitedStorage",
            "declarativeNetRequest",
            "scripting",
            "offscreen",
            "contextMenus"
        ],
        "optional_permissions": [
            "clipboardRead",
            "nativeMessaging"
        ],
        "host_permissions": [
            "<all_urls>"
        ],
        "commands": {
            "toggleTextScanning": {
                "suggested_key": {
                    "default": "Alt+Delete"
                },
                "description": "Toggle text scanning on/off"
            },
            "openInfoPage": {
                "description": "Open the info page"
            },
            "openSettingsPage": {
                "description": "Open the settings page"
            },
            "openSearchPage": {
                "suggested_key": {
                    "default": "Alt+Insert"
                },
                "description": "Open the search page in a new tab"
            },
            "openSearchPageCurrentTab": {
                "description": "Open the search page in the current tab"
            },
            "openPopupWindow": {
                "description": "Open the popup window"
            }
        },
        "web_accessible_resources": [
            {
                "resources": [
                    "popup.html",
                    "template-renderer.html",
                    "js/*",
                    "lib/resvg.wasm"
                ],
                "matches": [
                    "<all_urls>"
                ]
            }
        ],
        "content_security_policy": {
            "extension_pages": "default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; img-src blob: 'self'; style-src 'self' 'unsafe-inline'; media-src *; connect-src *",
            "sandbox": "sandbox allow-scripts; default-src 'self'; script-src 'self' 'unsafe-eval'; style-src 'unsafe-inline'"
        }
    };

    function makeEvent() {
        const listeners = new Set();
        return {
            _listeners: listeners,
            addListener(fn) { if (typeof fn === 'function') { listeners.add(fn); } },
            removeListener(fn) { listeners.delete(fn); },
            hasListener(fn) { return listeners.has(fn); },
            hasListeners() { return listeners.size > 0; },
            _dispatch(...args) { for (const fn of [...listeners]) { try { fn(...args); } catch (_) {} } }
        };
    }

    const onMessageEvent = makeEvent();
    const onConnectEvent = makeEvent();
    const onInstalledEvent = makeEvent();
    const onPermissionsAdded = makeEvent();
    const onPermissionsRemoved = makeEvent();
    const onCommandEvent = makeEvent();
    const onContextMenuClicked = makeEvent();
    const onOmniboxEntered = makeEvent();
    const onTabZoomChange = makeEvent();

    let lastErrorObj = null;
    const pendingRpc = new Map();
    let rpcSeq = 1;
    const clientId = `${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 10)}`;

    function dispatchLocalMessage(message, sender, sendResponse) {
        let responded = false;
        let asyncPending = false;
        const safeRespond = (val) => {
            if (responded) { return; }
            responded = true;
            sendResponse(val, null);
        };
        for (const fn of [...onMessageEvent._listeners]) {
            try {
                const ret = fn(message, sender, safeRespond);
                if (ret === true) {
                    asyncPending = true;
                } else if (ret && typeof ret.then === 'function') {
                    asyncPending = true;
                    ret.then(safeRespond, (err) => {
                        if (!responded) {
                            responded = true;
                            sendResponse(undefined, String(err && err.message ? err.message : err));
                        }
                    });
                }
            } catch (err) {
                if (!responded) {
                    responded = true;
                    sendResponse(undefined, String(err && err.message ? err.message : err));
                }
            }
        }
        if (!asyncPending && !responded) {
            responded = true;
            sendResponse(undefined, null);
        }
    }

    // Deliver broadcast/tab messages to this frame's chrome.runtime.onMessage listeners
    function deliverBroadcastLocally(message, sender) {
        if (!onMessageEvent._listeners.size) { return; }
        dispatchLocalMessage(message, sender || { id: EXT_ID, url: EXT_ORIGIN + '/' }, () => {});
    }

    rpcChannel.addEventListener('message', (ev) => {
        const data = ev.data;
        if (!data || typeof data !== 'object') { return; }

        // 1. Incoming RPC request aimed at Backend Host
        if (data.kind === 'rpc_req' && window.__YOMITAN_DESKTOP_BACKEND__ === true) {
            const sender = data.sender || { id: EXT_ID, url: EXT_ORIGIN + '/', tab: { id: 1, url: EXT_ORIGIN + '/' }, frameId: 0 };
            dispatchLocalMessage(data.message, sender, (result, error) => {
                try {
                    rpcChannel.postMessage({
                        kind: 'rpc_res',
                        id: data.id,
                        targetClient: data.fromClient,
                        result,
                        error
                    });
                } catch (e) {
                    rpcChannel.postMessage({
                        kind: 'rpc_res',
                        id: data.id,
                        targetClient: data.fromClient,
                        result: null,
                        error: String(e && e.message ? e.message : e)
                    });
                }
            });
            return;
        }

        // 2. Incoming RPC response aimed at this client
        if (data.kind === 'rpc_res' && data.targetClient === clientId) {
            const entry = pendingRpc.get(data.id);
            if (!entry) { return; }
            pendingRpc.delete(data.id);
            clearTimeout(entry.timer);
            entry.done(data.result, data.error);
            return;
        }

        // 3. Incoming tab/runtime broadcast (applicationBackendReady, applicationOptionsUpdated, applicationDatabaseUpdated, etc.)
        if (data.kind === 'tab_broadcast') {
            if (data.fromClient === clientId) { return; }
            deliverBroadcastLocally(data.message, data.sender);
        }
    });

    function broadcastToAllFrames(message) {
        const sender = { id: EXT_ID, url: location.href, tab: { id: 1, url: location.href }, frameId: 0 };
        // Notify local listeners in this window (excluding Backend._onMessageWrapper when action is a broadcast event)
        if (message && typeof message === "object" &&
            (message.action === "applicationOptionsUpdated" || message.action === "applicationDatabaseUpdated")) {
            deliverBroadcastLocally(message, sender);
        }
        // Broadcast via BroadcastChannel to all other windows & iframes (popup.html, search.html, settings.html)
        try {
            rpcChannel.postMessage({
                kind: 'tab_broadcast',
                fromClient: clientId,
                message,
                sender
            });
        } catch (_) {}
        // BroadcastChannel already delivers once to all same-origin windows & iframes (including ShadowDOM iframes); no duplicate walkFrames!
    }

    function sendRuntimeMessage(message, callback) {
        const invoke = (resolve, reject) => {
            const finish = (result, error) => {
                if (typeof callback === 'function') {
                    lastErrorObj = error ? { message: error } : null;
                    try { callback(result); } finally { lastErrorObj = null; }
                    if (resolve) { resolve(result); }
                } else if (error) {
                    if (reject) { reject(new Error(error)); }
                } else {
                    if (resolve) { resolve(result); }
                }
            };

            // If Backend Host sends a notification like applicationBackendReady, broadcast to all pages!
            if (window.__YOMITAN_DESKTOP_BACKEND__ === true && message && typeof message === 'object' &&
                (message.action === 'applicationBackendReady' ||
                 message.action === 'applicationOptionsUpdated' ||
                 message.action === 'applicationDatabaseUpdated')) {
                broadcastToAllFrames(message);
                finish(undefined, null);
                return;
            }

            // Fast-path 1: This window IS the Backend Host
            if (window.__YOMITAN_DESKTOP_BACKEND__ === true && onMessageEvent._listeners.size > 0) {
                const sender = { id: EXT_ID, url: location.href, tab: { id: 1, url: location.href }, frameId: 0 };
                dispatchLocalMessage(message, sender, finish);
                return;
            }

            // Fast-path 2: Same-window iframe whose top is the Backend Host (unique frameId per iframe!)
            try {
                if (window.top && window.top !== window && window.top.__YOMITAN_DESKTOP_BACKEND__ === true && window.top.__YOMITAN_DISPATCH_LOCAL__) {
                    const sender = { id: EXT_ID, url: location.href, tab: { id: 1, url: location.href }, frameId: myFrameId };
                    window.top.__YOMITAN_DISPATCH_LOCAL__(message, sender, finish);
                    return;
                }
            } catch (_) {}

            // Cross-window path (Popup WebView2 HWND <-> Main Shell WebView2 HWND via BroadcastChannel)
            const id = `${clientId}:${rpcSeq++}`;
            const timer = setTimeout(() => {
                if (pendingRpc.has(id)) {
                    pendingRpc.delete(id);
                    finish(undefined, 'Yomitan desktop backend did not respond in time');
                }
            }, 30000);
            pendingRpc.set(id, { done: finish, timer });
            rpcChannel.postMessage({
                kind: 'rpc_req',
                id,
                fromClient: clientId,
                message,
                sender: { id: EXT_ID, url: location.href, tab: { id: 2, url: location.href }, frameId: 0 }
            });
        };

        if (typeof callback === 'function') {
            invoke(null, null);
            return undefined;
        }
        return new Promise((resolve, reject) => invoke(resolve, reject));
    }

    // Assign a unique integer frameId per window/iframe so CrossFrameAPI (popup-preview <-> popup.html) works 100%!
    let myFrameId = 0;
    try {
        if (window.top && window.top !== window) {
            if (typeof window.top.__YOMITAN_FRAME_SEQ__ !== 'number') {
                window.top.__YOMITAN_FRAME_SEQ__ = 1;
            }
            myFrameId = window.top.__YOMITAN_FRAME_SEQ__++;
        }
    } catch (_) {
        myFrameId = Math.floor(1000 + Math.random() * 90000);
    }

    function registerFrameConnectTarget() {
        try {
            const topWin = window.top || window;
            if (!topWin.__YOMITAN_FRAME_CONNECT__) {
                topWin.__YOMITAN_FRAME_CONNECT__ = new Map();
            }
            if (!topWin.__YOMITAN_FRAME_MSG__) {
                topWin.__YOMITAN_FRAME_MSG__ = new Map();
            }
            topWin.__YOMITAN_FRAME_CONNECT__.set(myFrameId, (port) => {
                onConnectEvent._dispatch(port);
            });
            topWin.__YOMITAN_FRAME_MSG__.set(myFrameId, (message, sender) => {
                deliverBroadcastLocally(message, sender);
            });
            window.addEventListener('unload', () => {
                try { topWin.__YOMITAN_FRAME_CONNECT__.delete(myFrameId); } catch (_) {}
                try { topWin.__YOMITAN_FRAME_MSG__.delete(myFrameId); } catch (_) {}
            });
        } catch (_) {}
    }
    registerFrameConnectTarget();

    function createConnectedPortPair(name, targetFrameId) {
        const hostOnMsg = makeEvent();
        const hostOnDisc = makeEvent();
        const peerOnMsg = makeEvent();
        const peerOnDisc = makeEvent();
        let disconnected = false;
        const sender = { id: EXT_ID, url: location.href, tab: { id: 1, url: location.href }, frameId: targetFrameId || 0 };

        const hostPort = {
            name: name || '',
            sender,
            onMessage: hostOnMsg,
            onDisconnect: hostOnDisc,
            postMessage(msg) {
                if (disconnected) return;
                queueMicrotask(() => {
                    if (!disconnected) peerOnMsg._dispatch(msg, peerPort);
                });
            },
            disconnect() {
                if (disconnected) return;
                disconnected = true;
                queueMicrotask(() => peerOnDisc._dispatch(peerPort));
            }
        };
        const peerPort = {
            name: name || '',
            sender,
            onMessage: peerOnMsg,
            onDisconnect: peerOnDisc,
            postMessage(msg) {
                if (disconnected) return;
                queueMicrotask(() => {
                    if (!disconnected) hostOnMsg._dispatch(msg, hostPort);
                });
            },
            disconnect() {
                if (disconnected) return;
                disconnected = true;
                queueMicrotask(() => hostOnDisc._dispatch(hostPort));
            }
        };
        return { hostPort, peerPort };
    }

    window.__YOMITAN_DISPATCH_LOCAL__ = dispatchLocalMessage;
    window.__YOMITAN_DELIVER_BROADCAST__ = deliverBroadcastLocally;

    function createStorageArea(backing, prefix) {
        function readKey(k) {
            const raw = backing.getItem(prefix + k);
            if (raw === null) { return undefined; }
            try { return JSON.parse(raw); } catch (_) { return raw; }
        }
        return {
            get(keys, cb) {
                const out = {};
                if (keys === null || keys === undefined) {
                    for (let i = 0; i < backing.length; i++) {
                        const full = backing.key(i);
                        if (full && full.startsWith(prefix)) {
                            const k = full.slice(prefix.length);
                            out[k] = readKey(k);
                        }
                    }
                } else if (typeof keys === 'string') {
                    const v = readKey(keys);
                    if (v !== undefined) { out[keys] = v; }
                } else if (Array.isArray(keys)) {
                    for (const k of keys) {
                        const v = readKey(k);
                        if (v !== undefined) { out[k] = v; }
                    }
                } else if (typeof keys === 'object') {
                    for (const [k, def] of Object.entries(keys)) {
                        const v = readKey(k);
                        out[k] = (v !== undefined) ? v : def;
                    }
                }
                if (typeof cb === 'function') { cb(out); return; }
                return Promise.resolve(out);
            },
            set(items, cb) {
                if (items && typeof items === 'object') {
                    for (const [k, v] of Object.entries(items)) {
                        try { backing.setItem(prefix + k, JSON.stringify(v)); } catch (_) {}
                    }
                }
                if (typeof cb === 'function') { cb(); return; }
                return Promise.resolve();
            },
            remove(keys, cb) {
                const arr = Array.isArray(keys) ? keys : [keys];
                for (const k of arr) { backing.removeItem(prefix + k); }
                if (typeof cb === 'function') { cb(); return; }
                return Promise.resolve();
            },
            clear(cb) {
                const toDel = [];
                for (let i = 0; i < backing.length; i++) {
                    const full = backing.key(i);
                    if (full && full.startsWith(prefix)) { toDel.push(full); }
                }
                for (const k of toDel) { backing.removeItem(k); }
                if (typeof cb === 'function') { cb(); return; }
                return Promise.resolve();
            }
        };
    }

    function maybeCb(val, cb) {
        if (typeof cb === 'function') { cb(val); return undefined; }
        return Promise.resolve(val);
    }

    function makeDummyPort(name) {
        return {
            name: name || 'port',
            onMessage: makeEvent(),
            onDisconnect: makeEvent(),
            postMessage() {},
            disconnect() {}
        };
    }

    const storageShim = (() => {
        const memBacking = () => {
            const m = new Map();
            return {
                get length() { return m.size; },
                key(i) { return [...m.keys()][i] ?? null; },
                getItem(k) { return m.has(k) ? m.get(k) : null; },
                setItem(k, v) { m.set(k, String(v)); },
                removeItem(k) { m.delete(k); }
            };
        };
        let ls, ss;
        try { ls = window.localStorage; ls.getItem('__probe__'); } catch (_) { ls = memBacking(); }
        try { ss = window.sessionStorage; ss.getItem('__probe__'); } catch (_) { ss = memBacking(); }
        return {
            local: createStorageArea(ls, 'yomi_local_'),
            session: createStorageArea(ss, 'yomi_session_'),
            onChanged: makeEvent()
        };
    })();

    const chromeShim = {
        webview: nativeWebView,
        // NOTE: chrome.offscreen is intentionally OMITTED so Yomitan Backend runs
        // DictionaryDatabase, Translator, and ClipboardReader directly in-window!
        runtime: {
            id: EXT_ID,
            get lastError() { return lastErrorObj; },
            getURL(path) {
                const p = String(path || '');
                return EXT_ORIGIN + (p.startsWith('/') ? p : '/' + p);
            },
            getManifest() { return manifestData; },
            getPlatformInfo(cb) { return maybeCb({ os: 'win', arch: 'x86-64', nacl_arch: 'x86-64' }, cb); },
            getContexts(filter, cb) { return maybeCb([], cb); },
            sendMessage: sendRuntimeMessage,
            onMessage: onMessageEvent,
            onConnect: onConnectEvent,
            onInstalled: onInstalledEvent,
            openOptionsPage(cb) {
                uiChannel.postMessage({ type: 'switch_tab', tab: 'settings' });
                return maybeCb(undefined, cb);
            },
            connect(info) {
                const name = (info && typeof info === 'object' && info.name) ? String(info.name) : '';
                const { hostPort, peerPort } = createConnectedPortPair(name, myFrameId);
                try {
                    const topWin = window.top || window;
                    const reg = topWin.__YOMITAN_FRAME_CONNECT__;
                    const deliver = reg && reg.get(0);
                    if (typeof deliver === 'function') {
                        try { deliver(peerPort); } catch (_) {}
                        return hostPort;
                    }
                } catch (_) {}
                return makeDummyPort(name);
            },
            connectNative(name) { return makeDummyPort(name); }
        },
        storage: storageShim,
        tabs: {
            getCurrent(cb) { return maybeCb({ id: 1, url: location.href, active: true, windowId: 1 }, cb); },
            get(tabId, cb) { return maybeCb({ id: tabId, url: location.href, active: true, windowId: 1 }, cb); },
            query(info, cb) {
                return maybeCb([
                    { id: 1, url: EXT_ORIGIN + '/desktop/desktop-shell.html', active: true, windowId: 1 },
                    { id: 2, url: EXT_ORIGIN + '/desktop/desktop-popup.html', active: false, windowId: 2 }
                ], cb);
            },
            create(props, cb) {
                const url = String((props && props.url) || '');
                if (url.includes('settings.html')) { uiChannel.postMessage({ type: 'switch_tab', tab: 'settings', url }); }
                else if (url.includes('search.html')) { uiChannel.postMessage({ type: 'switch_tab', tab: 'search', url }); }
                else if (url.includes('info.html')) { uiChannel.postMessage({ type: 'switch_tab', tab: 'settings', url: '/settings.html' }); }
                return maybeCb({ id: 1, url }, cb);
            },
            update(tabId, props, cb) { return maybeCb({ id: tabId || 1, url: (props && props.url) || location.href }, cb); },
            remove(tabIds, cb) { return maybeCb(undefined, cb); },
            connect(tabId, info) {
                const name = (info && info.name) || '';
                const targetFrameId = (info && typeof info.frameId === 'number') ? info.frameId : 0;
                const { hostPort, peerPort } = createConnectedPortPair(name, targetFrameId);
                try {
                    const topWin = window.top || window;
                    const reg = topWin.__YOMITAN_FRAME_CONNECT__;
                    const deliver = reg && reg.get(targetFrameId);
                    if (typeof deliver === 'function') {
                        try { deliver(peerPort); } catch (_) {}
                        return hostPort;
                    }
                } catch (_) {}
                return makeDummyPort(name);
            },
            sendMessage(tabId, msg, opts, cb) {
                const fn = typeof opts === 'function' ? opts : cb;
                const targetFrameId = (opts && typeof opts === 'object' && typeof opts.frameId === 'number') ? opts.frameId : null;
                if (targetFrameId !== null) {
                    try {
                        const topWin = window.top || window;
                        const msgReg = topWin.__YOMITAN_FRAME_MSG__;
                        const deliver = msgReg && msgReg.get(targetFrameId);
                        if (typeof deliver === 'function') {
                            const sender = { id: EXT_ID, url: location.href, tab: { id: tabId || 1, url: location.href }, frameId: myFrameId };
                            queueMicrotask(() => deliver(msg, sender));
                            return maybeCb(undefined, fn);
                        }
                    } catch (_) {}
                }
                broadcastToAllFrames(msg);
                return maybeCb(undefined, fn);
            },
            getZoom(tabId, cb) {
                const fn = typeof tabId === 'function' ? tabId : cb;
                return maybeCb(1.0, fn);
            },
            onZoomChange: onTabZoomChange
        },
        windows: {
            getCurrent(cb) { return maybeCb({ id: 1, focused: true, type: 'normal' }, cb); },
            getAll(opts, cb) {
                const fn = typeof opts === 'function' ? opts : cb;
                return maybeCb([{ id: 1, focused: true, type: 'normal', tabs: [{ id: 1, url: location.href }] }], fn);
            },
            update(id, info, cb) { return maybeCb({ id }, cb); }
        },
        permissions: {
            contains(p, cb) { return maybeCb(true, cb); },
            getAll(cb) { return maybeCb({ permissions: manifestData.permissions, origins: ['<all_urls>'] }, cb); },
            request(p, cb) { return maybeCb(true, cb); },
            remove(p, cb) { return maybeCb(true, cb); },
            onAdded: onPermissionsAdded,
            onRemoved: onPermissionsRemoved
        },
        commands: {
            getAll(cb) { return maybeCb([], cb); },
            onCommand: onCommandEvent
        },
        action: {
            setBadgeText(d, cb) { return maybeCb(undefined, cb); },
            setBadgeBackgroundColor(d, cb) { return maybeCb(undefined, cb); },
            setTitle(d, cb) { return maybeCb(undefined, cb); }
        },
        contextMenus: {
            create(props, cb) { if (typeof cb === 'function') { cb(); } return (props && props.id) || 'ctx'; },
            remove(id, cb) { return maybeCb(undefined, cb); },
            removeAll(cb) { return maybeCb(undefined, cb); },
            onClicked: onContextMenuClicked
        },
        declarativeNetRequest: {
            getDynamicRules(cb) { return maybeCb([], cb); },
            getSessionRules(cb) { return maybeCb([], cb); },
            updateDynamicRules(opts, cb) { return maybeCb(undefined, cb); },
            updateSessionRules(opts, cb) { return maybeCb(undefined, cb); }
        },
        scripting: {
            getRegisteredContentScripts(filter, cb) {
                const fn = typeof filter === 'function' ? filter : cb;
                return maybeCb([], fn);
            },
            registerContentScripts(scripts, cb) { return maybeCb(undefined, cb); },
            unregisterContentScripts(filter, cb) { return maybeCb(undefined, cb); },
            insertCSS(inj, cb) { return maybeCb(undefined, cb); }
        },
        omnibox: {
            onInputEntered: onOmniboxEntered
        },
        i18n: {
            getUILanguage() { return 'en'; },
            getMessage(name) { return name || ''; }
        },
        extension: {
            isAllowedFileSchemeAccess(cb) { return maybeCb(true, cb); },
            isAllowedIncognitoAccess(cb) { return maybeCb(true, cb); }
        }
    };

    try {
        Object.defineProperty(window, 'chrome', { value: chromeShim, configurable: true, writable: true });
    } catch (_) {
        window.chrome = chromeShim;
    }

    // Native C++23 Smart Audio helper (Google Translate TTS -> disk cache -> offline SAPI fallback)
    window.__yomitanPlayOfflineTts = (text, reading) => {
        const spoken = String(reading || text || '').trim();
        if (!spoken) { return false; }
        if (nativeWebView && typeof nativeWebView.postMessage === 'function') {
            nativeWebView.postMessage(JSON.stringify({
                type: 'play_offline_tts',
                text: String(text || ''),
                reading: String(reading || '')
            }));
            return true;
        }
        if (window.parent && window.parent !== window) {
            try {
                window.parent.postMessage({
                    type: 'yomi_iframe_play_audio',
                    text: String(text || ''),
                    reading: String(reading || '')
                }, '*');
                return true;
            } catch (_) {}
        }
        return false;
    };

    if (nativeWebView && typeof window.speechSynthesis === 'object' && window.speechSynthesis) {
        const origSpeak = window.speechSynthesis.speak.bind(window.speechSynthesis);
        window.speechSynthesis.speak = function (utterance) {
            if (utterance && utterance.text && window.__yomitanPlayOfflineTts(utterance.text, utterance.text)) {
                if (typeof utterance.onend === 'function') { setTimeout(() => utterance.onend(new Event('end')), 50); }
                return;
            }
            return origSpeak(utterance);
        };
    }

    // Intercept Yomitan audio button clicks & internal settings links
    document.addEventListener('click', (ev) => {
        const link = ev.target && ev.target.closest ? ev.target.closest('a[href]') : null;
        if (link) {
            const href = link.getAttribute('href') || '';
            if (href.startsWith('/settings.html') || href.startsWith('settings.html')) {
                ev.preventDefault();
                uiChannel.postMessage({ type: 'switch_tab', tab: 'settings', url: href });
                if (nativeWebView && typeof nativeWebView.postMessage === 'function') {
                    nativeWebView.postMessage(JSON.stringify({ type: 'show_main_window' }));
                }
                return;
            }
        }
        // Point 7: Prevent unintended/accidental Kanji stroke-window switches from stray hover/synthetic events.
        // Only deliberate user mouse clicks (isTrusted && detail >= 1) on a kanji character are permitted.
        const kanjiEl = ev.target && ev.target.closest ? ev.target.closest('.kanji-link, .headword-kanji-link, [data-action="view-kanji"]') : null;
        if (kanjiEl && (!ev.isTrusted || ev.detail < 1)) {
            ev.preventDefault();
            ev.stopPropagation();
            return;
        }

        const btn = ev.target && ev.target.closest ? ev.target.closest('.action-button[data-action="play-audio"]') : null;
        if (!btn) { return; }
        const entry = btn.closest('.entry');
        if (!entry) { return; }
        const headword = entry.querySelector('.headword-term');
        const reading = entry.querySelector('.headword-reading');
        const termText = headword ? headword.textContent.trim() : '';
        const readText = reading ? reading.textContent.trim() : '';
        if (termText || readText) {
            ev.preventDefault();
            ev.stopPropagation();
            window.__yomitanPlayOfflineTts(termText, readText || termText);
        }
    }, true);
    window.addEventListener('unhandledrejection', (ev) => {
        const msg = String(ev && ev.reason && ev.reason.message ? ev.reason.message : ev.reason || '');
        if (msg.includes('displaySetCustomCss: frame state invalid')) {
            ev.preventDefault();
        }
    });

    // === YomiTanDesktop Fonts Directory Injector (Popup + Optional App-Wide) ===
    function applyDesktopFontConfig(cfg) {
        if (!cfg || typeof cfg !== 'object') return;
        let styleEl = document.getElementById('yomitan-desktop-font-style');
        if (!styleEl) {
            styleEl = document.createElement('style');
            styleEl.id = 'yomitan-desktop-font-style';
            (document.head || document.documentElement).appendChild(styleEl);
        }
        const cssParts = [];
        const fonts = Array.isArray(cfg.fonts) ? cfg.fonts : [];
        for (const f of fonts) {
            if (!f || !f.family || !f.file) continue;
            const fam = String(f.family).replace(/"/g, '\"');
            const url = 'https://yomitan-fonts.local/' + encodeURIComponent(String(f.file));
            cssParts.push(`@font-face { font-family: "${fam}"; src: url("${url}"); font-display: swap; }`);
        }
        const sel = String(cfg.selectedFont || '').trim();
        const isPopupDoc = /popup|preview/i.test(location.pathname || '');
        if (sel) {
            const safeFam = sel.includes(',') ? sel : `"${sel.replace(/"/g, '\"')}", "Yu Gothic UI", "Meiryo", sans-serif`;
            if (cfg.applyAll) {
                cssParts.push(`html, body, button, input, select, textarea, .entry, .gloss-content, .headword, .reading, * { font-family: ${safeFam} !important; }`);
            } else if (isPopupDoc) {
                cssParts.push(`html, body, .entry, .gloss-content, .headword, .reading, .gloss-item, .tag, .frequency-value, .popup-bar, .trans-bar, * { font-family: ${safeFam} !important; }`);
            }
        }
        styleEl.textContent = cssParts.join('\n');
    }

    window.__YOMITAN_APPLY_DESKTOP_FONT__ = applyDesktopFontConfig;

    function hydrateDesktopFont() {
        try {
            const raw = localStorage.getItem('yomitan_desktop_font_cfg');
            if (raw) applyDesktopFontConfig(JSON.parse(raw));
        } catch (_) {}
    }
    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', hydrateDesktopFont);
    } else {
        hydrateDesktopFont();
    }
    try {
        uiChannel.addEventListener('message', (ev) => {
            if (ev.data && ev.data.type === 'font_config_changed' && ev.data.config) {
                try { localStorage.setItem('yomitan_desktop_font_cfg', JSON.stringify(ev.data.config)); } catch (_) {}
                applyDesktopFontConfig(ev.data.config);
            }
        });
    } catch (_) {}

})();
