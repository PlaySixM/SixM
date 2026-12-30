// SixM game API for UI resources (C010). Use with msix_ui SDK (msix-ui.d.ts): this file
// augments its MsixUI.Methods and MsixUI.Events, so `msix.request('bank.deposit', { amount: 50 })` and
// `msix.on('wallet.changed', w => ...)` are type-checked.
//
// Sources (keep in step; the owners decide the shapes):
// - Methods: the SixM server's UI calls (server/gameplay.cpp uiCall, the server side) and the UI host's
//   method table (ui_host/ui/demo_api.json, the UI library's schemas).
// - Events: wallet.changed, inventory.changed, gameplay.character.* (the server side); world.state,
//   player.*, vehicle.*, peer.appearance (C009, SixM docs/GAMEPLAY_CAPABILITIES_C009.md, "Notices to
//   players"); runtime.world_ready / runtime.world_lost (the SixM client, C010).
//
// A page can call a method or receive an event only if its manifest grants it ("app.call:bank.*",
// "app.events:wallet.changed", "script.events:gameplay.character.selected"); the UI host and the game
// both enforce the grants. Money in these methods is whole dollars. Error codes include invalid_params,
// not_found, permission_denied, server_unavailable, too_large (a reply that cannot fit one record) and
// cursor_expired (a paged list changed: start again from the first page).
export {};

declare global {
    namespace SixM {
        type Id = string;

        interface Wallet { cash: number; bank: number; }

        interface InventoryItem {
            /** The instance id, or the item's definition id when the instance id is longer than 32
             *  characters (flagged for future correction): treat it as an opaque string. */
            id: string;
            name: string;
            category: string;
            quantity: number;
            weight: number;
            usable: boolean;
        }
        /** Paging (the server side, SixM integration/ui-bounded-replies 7d3a19f, docs/UI_PAGES.md): lists that
         *  can grow come in pages that each fit one 4096-byte record. Read a whole list by calling again
         *  with `cursor: next_cursor` until it is null; on the error `cursor_expired` start again. The fields
         *  are optional because servers before that change do not send them. */
        interface PageParams {
            /** The previous page's next_cursor (at most 40 characters); absent or null: the first page. */
            cursor?: string | null;
            /** Most entries in the page, 1-50 (default 50). */
            limit?: number;
        }
        interface Page {
            /** Entries in the whole list. */
            total?: number;
            /** 16 hex digits; changes whenever any entry of the list changes. */
            revision?: string;
            /** The cursor for the next page, or null on the last page. */
            next_cursor?: string | null;
        }

        /** weight and capacity are always those of the whole inventory; items may be the first page only. */
        interface Inventory extends Page { items: InventoryItem[]; weight: number; capacity: number; }

        /** A character's appearance document, validated by the server against the published runtime
         *  capabilities (characters.capabilities). Its members are defined by that document. */
        type Appearance = Record<string, unknown>;
        interface AppearanceV2 { schema: 2; model: string; preset?: string; parameters?: Record<string, unknown>; items?: Record<string, unknown>; traits?: Record<string, unknown>; }
        interface AppearanceRecord { character_id: Id; revision: number; catalogue: string; appearance: Appearance; runtime_model?: string; }
        interface ModelSummary { id: string; label: string; archetype: string; support: 'verified' | 'experimental' | 'synthetic' | 'planned'; slots: string[]; parameters: number; presets: {id: string; label: string}[]; }
        /** Character entries no longer include "metadata" (7d3a19f). */
        interface CharacterSummary { id: Id; name: string; selected?: boolean; [key: string]: unknown; }

        interface BankTransaction { id: string; kind: string; amount: number; detail: string; }
        interface Payee { id: string; name: string; }
        interface BankSummary extends Wallet {
            transactions: BankTransaction[];
            /** Other playing sessions (transfer targets), sorted by name: the first page. */
            payees: Payee[];
            /** Paging of payees (7d3a19f): continue with bank.payees { cursor: payees_next_cursor }. */
            payees_total?: number;
            payees_revision?: string;
            payees_next_cursor?: string | null;
        }

        interface HudSnapshot extends Wallet { health: number; armor: number; job: string; }

        interface Location { x: number; y: number; z: number; heading: number; world: string; }
    }

    namespace MsixUI {
        interface Methods {
            // Characters (no active character needed)
            'characters.appearance_models': { params: SixM.PageParams; result: SixM.Page & { catalogue: string; runtime: string; models: SixM.ModelSummary[] } };
            'characters.appearance_get': { params: Record<string, never>; result: SixM.AppearanceRecord };
            'characters.appearance_save': { params: { expected_character_id: SixM.Id; catalogue: string; revision: number; appearance: SixM.AppearanceV2 }; result: SixM.AppearanceRecord };
            'characters.account': { params: null; result: Record<string, unknown> };
            /** Paged (7d3a19f): cursor and limit go in the same object as account_id (which the server ignores). */
            'characters.list': { params: null | (SixM.PageParams & { account_id?: SixM.Id }); result: SixM.Page & { account_id: SixM.Id; characters: SixM.CharacterSummary[]; max_characters: number } };
            'characters.get': { params: { character_id: SixM.Id }; result: Record<string, unknown> };
            'characters.capabilities': { params: null; result: Record<string, unknown> };
            'characters.create': { params: { name: string; appearance: SixM.Appearance }; result: Record<string, unknown> };
            'characters.select': { params: { character_id: SixM.Id }; result: Record<string, unknown> };
            'characters.retire': { params: { character_id: SixM.Id }; result: { retired: true } };
            // Need the active character
            'characters.set_appearance': { params: { appearance: SixM.Appearance }; result: { character_id: SixM.Id; appearance: SixM.Appearance } };
            'wallet.get': { params: null; result: SixM.Wallet };
            'hud.snapshot': { params: null; result: SixM.HudSnapshot };
            'bank.summary': { params: null; result: SixM.BankSummary };
            /** New in 7d3a19f; granted by app.call:bank.* or app.call:bank.payees. */
            'bank.payees': { params: null | SixM.PageParams; result: SixM.Page & { payees: SixM.Payee[] } };
            'bank.deposit': { params: { amount: number }; result: SixM.Wallet };
            'bank.withdraw': { params: { amount: number }; result: SixM.Wallet };
            'bank.transfer': { params: { to: string; amount: number; reference?: string }; result: SixM.Wallet };
            'inventory.list': { params: null | SixM.PageParams; result: SixM.Inventory };
            /** The result is the inventory's first page after the drop. */
            'inventory.drop': { params: { item: string; quantity: number }; result: SixM.Inventory };
            /** Always [] for now (a stub on the server). */
            'jobs.list': { params: null; result: unknown[] };
        }

        interface Events {
            // the server side
            'wallet.changed': SixM.Wallet;
            'inventory.changed': SixM.Inventory;
            // C009 gameplay state (server-authoritative)
            'world.state': {
                /** at, weather_changed_at: Unix milliseconds; revision, transition_s: integers. */
                revision: number; at: number;
                clock: { day: number; hour: number; minute: number; second: number; time_scale: number; frozen: boolean };
                weather: string; previous_weather: string; weather_changed_at: number; transition_s: number;
                /** true while a weather cycle runs */ weather_cycle: boolean;
                /** 0..1 per density kind */ density: Record<string, number>;
            };
            'player.vitals': {
                character_id: SixM.Id; health: number; max_health: number; armor: number; max_armor: number;
                state: 'alive' | 'dead'; cause: string | null; source: string | null; died_at: number | null;
                deaths: number; respawned_at: number | null;
            };
            'player.damaged': { cause: string; source: string; health_lost: number; armor_lost: number; killed: boolean };
            'player.died': { cause: string | null; deaths: number };
            'player.respawned': { location: SixM.Location; health: number; armor: number };
            /** instance: "world" by default; interior_id: "" in the open world; property_id: "" unless entered
             *  through msix.instances.enter_property; location: where the server placed the character, or null. */
            'player.instance': { instance: string; interior_id: string; property_id: string; location: SixM.Location | null };
            /** Up to stream_hz per vehicle: grant it only to interfaces that need it. */
            'vehicle.state': {
                vehicle_id: string; generation: string; stream_interval_ms: number; model: string; plate: string; locked: boolean; condition: number;
                x: number; y: number; z: number; heading: number; world: string; seats: (string | false)[];
                /** C013: the replicated world entity (decimal string) while the vehicle is replicated. */
                entity?: string;
                /** C013 (msix_gameplay 0.5): damage per part, 0-1000; condition follows the weakest. */
                health?: { engine: number; body: number; tank: number };
                /** C013: deleted when it leaves the world (rentals, spawned cars). */
                temporary?: boolean;
            };
            'vehicle.removed': { vehicle_id: string };
            /** Meant for the runtime (dressing remote characters), not for pages. */
            'peer.appearance': { session: string; entity: string; generation: string; appearance: SixM.Appearance; selection?: number; catalogue?: string; revision?: number; part?: number; parts?: number };
            /** Owner-only notices on servers requiring runtime readiness. IDs are decimal strings. */
            'session.loading': { server: string; message: string; phase: 'account' | 'character' | 'world' };
            'session.spawned': { entity: string; selection: string };
            // The SixM client: the game's world went away (loading, reload, quit) or came back.
            'runtime.world_lost': { generation: number };
            'runtime.world_ready': { generation: number };
            /** C009: a state too large for a notice arrives as "<name>.too_large" with empty data. */
            [name: `${string}.too_large`]: Record<string, never>;
        }

        /** The character service's functions, as pages call them through msix.script.call(fn, params)
         *  (grant with "script.call:characters.*"). The server answers them as the methods above. */
        interface ScriptFunctions {
            'characters.appearance_models': { args: [params: Methods['characters.appearance_models']['params']]; result: Methods['characters.appearance_models']['result'] };
            'characters.appearance_get': { args: [params: Record<string, never>]; result: SixM.AppearanceRecord };
            'characters.appearance_save': { args: [params: Methods['characters.appearance_save']['params']]; result: SixM.AppearanceRecord };
            'characters.account': { args: [params?: null]; result: Methods['characters.account']['result'] };
            'characters.list': { args: [params?: Methods['characters.list']['params']]; result: Methods['characters.list']['result'] };
            'characters.get': { args: [params: Methods['characters.get']['params']]; result: Methods['characters.get']['result'] };
            'characters.capabilities': { args: [params?: null]; result: Methods['characters.capabilities']['result'] };
            'characters.create': { args: [params: Methods['characters.create']['params']]; result: Methods['characters.create']['result'] };
            'characters.select': { args: [params: Methods['characters.select']['params']]; result: Methods['characters.select']['result'] };
            'characters.retire': { args: [params: Methods['characters.retire']['params']]; result: Methods['characters.retire']['result'] };
            'characters.set_appearance': { args: [params: Methods['characters.set_appearance']['params']]; result: Methods['characters.set_appearance']['result'] };
        }

        interface ScriptEvents {
            // the server side: "script" events (grant with "script.events:...").
            'gameplay.character.created': { v: 1; account_id: SixM.Id; character_id: SixM.Id };
            'gameplay.character.selected': { v: 1; account_id: SixM.Id; character_id: SixM.Id };
            'gameplay.character.retired': { v: 1; account_id: SixM.Id; character_id: SixM.Id };
            'gameplay.character.appearance_changed': { v: 1; account_id: SixM.Id; character_id: SixM.Id };
        }
    }
}
