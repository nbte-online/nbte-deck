/* store.js - the store page with tiles (App Installer, Settings, "App store view: tiles").
 *
 * Shown by the Browser app on the head unit. It reads the catalog deck-qnx keeps (GET /nbte/apps) and asks the plugin
 * to open an app's card in the HMI (POST /nbte/card/Deck). It installs nothing itself: Install, Update and Remove are
 * on that card. Plain ES5: the engine on the head unit is old. STORE_ICONS comes from store-icons.js.
 */
(function () {
    'use strict';

    var POLL_MS = 1500;
    var TEXTS = {
        en: { title: 'Add apps', options: 'Options', restartList: 'Restart iDrive',
              installed: 'Installed', update: 'Update to',
              community: 'Community apps: not ours and not checked by us', wait: 'Asking nbte.online for the apps…',
              offline: 'No connection to nbte.online', empty: 'No apps for this car yet',
              pair: 'This car is not connected to an account. Connect it in Options.',
              restart: 'Restart iDrive to finish', silent: 'App Installer does not answer' },
        ru: { title: 'Установка приложений', options: 'Опции', restartList: 'Перезапуск iDrive',
              installed: 'Установлено',
              update: 'Обновить до', community: 'Приложения сообщества: не наши и нами не проверены',
              wait: 'Запрашиваем приложения у nbte.online…', offline: 'Нет связи с nbte.online',
              empty: 'Для этой машины приложений пока нет',
              pair: 'Машина не привязана к аккаунту. Привязать её можно в опциях.',
              restart: 'Перезапустите iDrive, чтобы закончить',
              silent: 'App Installer не отвечает' }
    };
    var shown = '';

    function byId(id) { return document.getElementById(id); }

    /* done(text) with the answer, done(null) when there is none */
    function request(method, path, body, done) {
        var r = new XMLHttpRequest();
        r.open(method, path, true);
        r.timeout = 1500;
        r.setRequestHeader('X-NBTE', '1');
        r.onreadystatechange = function () {
            if (r.readyState === 4) done(r.status === 200 ? r.responseText : null);
        };
        r.send(body);
    }

    function openCard(event) {
        request('POST', '/nbte/card/Deck', event.currentTarget.getAttribute('data-open'), function () {});
    }

    function add(parent, tag, className, text) {
        var node = document.createElement(tag);
        if (className) node.className = className;
        if (text) node.textContent = text;
        parent.appendChild(node);
        return node;
    }

    /* our own drawings from store-icons.js; an app without one gets the first letter of its name */
    function addIcon(tile, app) {
        var icon = Object.prototype.hasOwnProperty.call(STORE_ICONS, app.id) ? STORE_ICONS[app.id] : null;
        var holder;
        if (!icon) { add(tile, 'span', 'letter', app.name.charAt(0).toUpperCase()); return; }
        holder = document.createElement('div');
        holder.innerHTML = '<svg viewBox="0 0 44 44"><defs><linearGradient id="g-' + app.id + '" x1="0" y1="0" x2="1"' +
            ' y2="1"><stop offset="0" stop-color="' + icon[0] + '"/><stop offset="1" stop-color="' + icon[1] +
            '"/></linearGradient></defs><rect width="44" height="44" rx="10" fill="url(#g-' + app.id + ')"/>' +
            '<g transform="translate(10 10)" fill="none" stroke="#fff" stroke-width="1.8" stroke-linecap="round"' +
            ' stroke-linejoin="round">' + icon[2] + '</g></svg>';
        tile.appendChild(holder.firstChild);
    }

    function addTile(apps, app, t) {
        var tile = add(apps, 'button', '', '');
        tile.setAttribute('data-open', app.id);
        tile.onclick = openCard;
        addIcon(tile, app);
        add(tile, 'span', 'name', app.name || app.id);
        if (app.update) add(tile, 'span', 'state update', t.update + ' ' + app.latest);
        else add(tile, 'span', 'state', app.installed ? t.installed : app.latest);
    }

    function addTiles(apps, store, t) {
        var i, own = 0, others = 0;
        for (i = 0; i < store.apps.length; i++) {
            if (store.apps[i].community) others++;
            else { addTile(apps, store.apps[i], t); own++; }
        }
        if (!own) add(apps, 'p', '', t.empty);
        if (others) add(apps, 'p', '', t.community);
        for (i = 0; i < store.apps.length; i++) if (store.apps[i].community) addTile(apps, store.apps[i], t);
    }

    /* The tile or button that had the controller's focus keeps it when the page is drawn again. The focus starts on the
     * page's first button: the head unit loses a turn to the left at the start, so nothing may lie before it. */
    function focusOn(name) {
        var i, all = document.querySelectorAll('button');
        for (i = 0; i < all.length; i++) if (all[i].getAttribute('data-open') === name) { all[i].focus(); return; }
        byId('options').focus();
    }

    function show(store) {
        var t = TEXTS[store.language] || TEXTS.en, apps = byId('apps');
        var name = document.activeElement ? document.activeElement.getAttribute('data-open') : null;
        byId('title').textContent = t.title;
        byId('options').textContent = t.options;
        byId('restart').textContent = t.restartList;
        byId('restart').hidden = !store.restart;
        byId('status').textContent = store.error || (store.restart ? t.restart : store.status);
        byId('status').className = store.error ? 'error' : '';
        apps.innerHTML = '';
        if (!store.known) add(apps, 'p', '', store.online ? t.wait : t.offline);
        else if (!store.paired) add(apps, 'p', '', t.pair);
        else addTiles(apps, store, t);
        focusOn(name);
    }

    function poll() {
        request('GET', '/nbte/apps', null, function (text) {
            var store = null;
            try { store = text && JSON.parse(text); } catch (e) { store = null; }
            if (store && text !== shown) { shown = text; show(store); }
            if (!store && !shown) byId('status').textContent = TEXTS.en.silent;
            setTimeout(poll, POLL_MS);
        });
    }

    byId('restart').onclick = openCard;
    byId('options').onclick = openCard;
    poll();
}());
