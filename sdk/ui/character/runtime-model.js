// Extension of the existing Characters page. All calls use its current resource grant.
(() => {
    const mount = document.querySelector('.mx-header-end');
    if (!mount || document.querySelector('#sixm-model-controls')) return;
    const previewBadge = mount.querySelector('.mx-chip.warn');
    if (previewBadge && previewBadge.textContent.trim() === 'Mock data') {
        previewBadge.textContent = 'Illustrated preview';
        previewBadge.title = 'The preview illustrates the creator settings. In-game clothing may differ.';
    }
    const panel = document.createElement('section');
    panel.id = 'sixm-model-controls';
    const load = document.createElement('button');
    load.className = 'mx-btn';
    load.textContent = 'Player model';
    const select = document.createElement('select');
    select.setAttribute('aria-label', 'Multiplayer character model');
    const save = document.createElement('button');
    save.className = 'mx-btn primary';
    save.textContent = 'Save preferred model';
    const status = document.createElement('p');
    status.setAttribute('role', 'status');
    select.hidden = save.hidden = true;
    panel.append(load, select, save);
    document.querySelector('.mx-footer').prepend(status);
    mount.append(panel);
    let current;
    const call = (name, args) => msix.script.call('characters.appearance_' + name, args);
    // The B010 editor describes schema-1 server data. On the Larp catalogue its
    // illustrated sliders cannot change a worn garment. Keep identity creation and Play.
    let liveCatalogue = false;
    const editor = document.querySelector('#edit-view .editor');
    const avatar = document.querySelector('#avatar');
    const cards = document.querySelector('#character-list');
    function setLegacyControls(hidden) {
        editor.hidden = avatar.hidden = hidden;
        for (const edit of cards.querySelectorAll('[data-key^="edit:"]')) edit.hidden = hidden;
    }
    // Legacy servers without C011 continue to use their existing resource controls.
    let hideLegacy = false;
    setLegacyControls(hideLegacy);
    new MutationObserver(() => setLegacyControls(hideLegacy)).observe(cards, {childList: true});
    async function identifyCatalogue() {
        const page = await call('models', {limit: 1});
        liveCatalogue = page.runtime === 'larp-1.3.0-scarlett-1.0.2.1';
        hideLegacy = liveCatalogue;
        setLegacyControls(hideLegacy);
        if (liveCatalogue && previewBadge) {
            previewBadge.textContent = 'In-game model';
            previewBadge.title = 'This build can mirror the observed base model.';
        }
    }
    async function read() {
        current = undefined;
        select.replaceChildren();
        const owner = await call('get', {});
        let cursor = null;
        do {
            const page = await call('models', {cursor, limit: 25});
            if (page.catalogue !== owner.catalogue) throw new Error('Catalogue changed. Open the model list again.');
            for (const model of page.models) {
                if (model.support !== 'verified' && model.support !== 'experimental') continue;
                select.add(new Option(model.label + (model.support === 'experimental' ? ' (experimental)' : ''), model.id));
            }
            cursor = page.next_cursor;
        } while (cursor);
        if (!select.length) throw new Error('No supported multiplayer models are available.');
        current = owner;
        if (owner.appearance.schema === 2) select.value = owner.appearance.model;
        select.hidden = save.hidden = false;
        if (owner.runtime_model === 'unavailable')
            status.textContent = 'Your current in-game model is outside the multiplayer catalogue.';
        else if (owner.runtime_model)
            status.textContent = 'Peers follow your in-game model (' + owner.runtime_model + '). The saved model is your profile preference. Clothing sync is pending.';
        else status.textContent = 'Choose a preferred multiplayer model. Clothing is chosen by the game.';
    }
    function run(action) {
        load.disabled = save.disabled = true;
        action().catch(error => {
            current = undefined;
            select.hidden = save.hidden = true;
            status.textContent = error.message || 'The server declined this change.';
        }).finally(() => { load.disabled = save.disabled = false; });
    }
    async function refreshModel() {
        await identifyCatalogue();
        await read();
    }
    load.addEventListener('click', () => run(refreshModel));
    // Character selection can change while the page is open. Refresh the owner revision.
    msix.script.on('gameplay.character.selected', () => run(refreshModel));
    identifyCatalogue().then(() => { if (liveCatalogue) run(read); }).catch(() => {
        status.textContent = 'Select a character, then open Player model to check the available controls.';
    });
    save.addEventListener('click', () => run(async () => {
        if (!current || !select.value) return;
        const same = current.appearance.schema === 2 && current.appearance.model === select.value;
        current = await call('save', {expected_character_id: current.character_id, catalogue: current.catalogue,
            revision: current.revision, appearance: same ? current.appearance : {schema: 2, model: select.value}});
        status.textContent = current.runtime_model
            ? 'Choice saved. This session follows your in-game model.'
            : 'Server saved the multiplayer model.';
    }));
})();
