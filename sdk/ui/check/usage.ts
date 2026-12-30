// Type check of sdk/ui/sixm-game.d.ts with msix-ui.d.ts (tests/ui-types.ps1 copies both beside it).
/// <reference path="./msix-ui.d.ts" />
/// <reference path="./sixm-game.d.ts" />
async function ok() {
  msix.on('vehicle.state', (e) => { const generation: string = e.generation; const delay: number = e.stream_interval_ms; });
  msix.on('vehicle.state', (e) => { const engine: number | undefined = e.health?.engine; const entity: string | undefined = e.entity; const rental: boolean | undefined = e.temporary; });
  msix.on('player.damaged', (e) => { const attributedTo: string = e.source; });
  const record = await msix.script.call('characters.appearance_get', {});
  const models = await msix.script.call('characters.appearance_models', {});
  if (models.models.length)
    await msix.script.call('characters.appearance_save', { expected_character_id: record.character_id, catalogue: models.catalogue, revision: record.revision, appearance: { schema: 2, model: models.models[0].id } });
  const w = await msix.request('bank.deposit', { amount: 50 });
  const cash: number = w.cash;
  const inv = await msix.request('inventory.drop', { item: 'water', quantity: 1 });
  const first: string = inv.items[0].id;
  const list = await msix.request('characters.list', null);
  const max: number = list.max_characters;
  msix.on('wallet.changed', (e) => { const b: number = e.bank; });
  msix.on('player.vitals', (v) => { const s: 'alive' | 'dead' = v.state; });
  msix.on('session.loading', (event) => { const phase: 'account' | 'character' | 'world' = event.phase; });
  msix.on('session.spawned', (event) => {
    const entity: string = event.entity;
    // @ts-expect-error Selection IDs are transmitted as decimal strings.
    const selection: number = event.selection;
  });
  msix.on('runtime.world_lost', (e) => { const g: number = e.generation; });
  const created = await msix.script.call('characters.select', { character_id: 'c1' });
  const all = await msix.script.call('characters.list');
  const n: number = all.characters.length;
  // Paging: read the whole inventory and the payees, page by page.
  let page = await msix.request('inventory.list', null);
  while (page.next_cursor) page = await msix.request('inventory.list', { cursor: page.next_cursor, limit: 50 });
  const payees = await msix.request('bank.payees', { limit: 10 });
  const firstPayee: string | undefined = payees.payees[0]?.name;
  const more: string | null | undefined = (await msix.request('bank.summary', null)).payees_next_cursor;
  return [cash, first, max];
}
async function bad() {
  // @ts-expect-error amount must be a number
  await msix.request('bank.deposit', { amount: '50' });
  // @ts-expect-error characters.select needs a character_id
  await msix.script.call('characters.select', { id: 1 });
  // @ts-expect-error limit is a number
  await msix.request('inventory.list', { limit: '50' });
  // @ts-expect-error inventory.drop needs quantity
  await msix.request('inventory.drop', { item: 'water' });
  msix.on('wallet.changed', (e) => {
    // @ts-expect-error no such member
    const x = e.gold;
  });
}
