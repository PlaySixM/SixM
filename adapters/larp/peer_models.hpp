#pragma once
#include "shared/types.hpp"
#include "creator_catalogue.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <charconv>
#include <limits>
#include <map>
#include <optional>

namespace sixm::larp {
// The shipped catalogue contains only base models. Any catalogue with outfit slots,
// morph parameters or multipart visual documents requires a qualified renderer.
// SixM Online's character creator adds the game's own people (creator_catalogue.hpp) as base models: the catalogue that
// lists them has its own etag, and the catalogue of servers without them (three models) is still accepted.
inline constexpr std::string_view modelCatalogue = creatorAppearanceEtag;
inline constexpr std::string_view legacyModelCatalogue = "8a5a65a38008785d";
// 0.2.42.1: the creator catalogues of 0.2.39-0.2.41.x servers (each release that added people changed the etag). Model
// ids are names, so a person this client knows is the same person in every one of them and the rest stay "unavailable":
// without these, a 0.2.42 client on a 0.2.41 server ignored its own look and never reported a model (never admitted).
inline constexpr std::string_view olderCreatorCatalogues[] = {"9d40d88f7d11326f", "ecaccfbad0c8c812"};
inline bool knownModelCatalogue(std::string_view etag) {
    if (etag==modelCatalogue || etag==legacyModelCatalogue) return true;
    for (auto older : olderCreatorCatalogues) if (etag==older) return true;
    return false;
}
inline constexpr std::pair<Id,std::string_view> baseModels[]={
    {0x6B13B6B43F959856ull,"lucia"}, {0xFBF1DAE41545B75Dull,"jason"}, {0x0323EA959DAF6D5Cull,"ambient_activewear"}};
inline std::string_view modelName(Id key) {
    for (auto [id,name]:baseModels) if (key==id) return name;
    if (const auto *person=creatorFaceByKey(key)) return person->id;
    return "unavailable";
}
inline Id modelKey(std::string_view name) {
    for (auto [id,label]:baseModels) if (name==label) return id;
    for (const auto &person:creatorFaces) if (name==person.id) return person.key;
    return 0;
}
enum class PeerModelPolicy { allowFallback, requireDocument, requireObservation };

class PeerModels {
    /// `held`: the last body this player was shown with (0.2.43 two-client test: a death, a respawn or a ragdoll
    /// reports the runtime model "unavailable", then a new selection without an observation, for 20-31 s; the player's
    /// replica was released and the player vanished next to the viewer). It stays the presented body while the newest
    /// appearance cannot be shown, for at most holdMs from when it stopped being presentable (`since`, 0: presentable),
    /// so a character switched to a body nobody can draw is not shown as the old one for ever.
    struct Selection { Id selection, revision, model, observedRevision, held{}, since{}; };
    using Key = std::pair<Id,Id>;
    std::map<Key, Selection> selected;
    static bool presentable(const Selection& look, PeerModelPolicy policy) {
        return !((!look.model && policy != PeerModelPolicy::allowFallback) || look.model == std::numeric_limits<Id>::max() ||
                 (policy == PeerModelPolicy::requireObservation && !look.observedRevision));
    }
    static Id identifier(const msix::rt::json::Value* v) {
        if (!v || !v->is_string()) return 0;
        const auto& s=v->string();
        Id n{};
        auto p=std::from_chars(s.data(),s.data()+s.size(),n);
        return p.ec==std::errc{} && p.ptr==s.data()+s.size() ? n : 0;
    }
public:
    bool known(Id entity, Id generation) const { return selected.contains({entity,generation}); }
    Id get(Id entity, Id generation) const {
        auto it=selected.find({entity,generation});
        return it==selected.end() ? 0 : it->second.model;
    }
    // An empty result withdraws only the owned character from presentation.
    // A zero key explicitly permits the configured model in legacy trials.
    // `nowMs` (GetTickCount64): while the newest appearance cannot be shown, the body held from before is, for holdMs.
    static constexpr Id holdMs = 60000;
    std::optional<Id> presentationModel(Id entity, Id generation, PeerModelPolicy policy, Id nowMs = 0) const {
        auto it = selected.find({entity, generation});
        if (it == selected.end())
            return policy == PeerModelPolicy::allowFallback ? std::optional<Id>{0} : std::nullopt;
        const auto& look = it->second;
        if (presentable(look, policy)) return look.model;
        if (look.held && look.since && nowMs >= look.since && nowMs - look.since <= holdMs) return look.held;
        return std::nullopt;
    }
    void forget(Id entity, Id generation) { selected.erase({entity,generation}); }
    bool receive(std::string_view text, Id nowMs = 0) {
        namespace json=msix::rt::json;
        json::Value msg;
        json::ParseError error;
        if (!json::parse(text,msg,error)) return false;
        auto eq=[](auto p,std::string_view s){return p && p->is_string() && p->string()==s;};
        auto integer=[](auto p)->Id{return p && p->is_integer() && p->number()>0 && p->number()<=9007199254740991. ? Id(p->number()) : 0;};
        auto script=msg.find("script"), d=msg.find("data");
        if (!eq(msg.find("t"),"event") || !eq(msg.find("name"),"peer.appearance") ||
            !script || !script->is_bool() || script->boolean() || !d || !d->find("catalogue") || !d->find("catalogue")->is_string() ||
            !knownModelCatalogue(d->find("catalogue")->string()) ||
            !identifier(d->find("session"))) return false;
        const auto part=integer(d->find("part")), parts=integer(d->find("parts"));
        if (!part || part>parts) return false;
        Key key{identifier(d->find("entity")),identifier(d->find("generation"))};
        auto selection=integer(d->find("selection")), rev=integer(d->find("revision"));
        auto doc=d->find("appearance");
        if (!key.first || !key.second || !selection || !rev || !doc) return false;
        auto it=selected.find(key);
        const auto obs=integer(d->find("runtime_revision"));
        if (it!=selected.end() && (selection<it->second.selection || (selection==it->second.selection &&
            (rev<it->second.revision || obs<it->second.observedRevision || (rev==it->second.revision && obs==it->second.observedRevision))))) return false;
        if (it==selected.end() && selected.size()>=256) return false;
        Id model{};
        bool needsComponents=parts>1;
        const auto schema=integer(doc->find("schema"));
        if (schema==2) {
            if (doc->find("traits")) return false;
            if (auto preset=doc->find("preset")) {
                if (!preset->is_string()) return false;
                needsComponents=true;
            }
            for (auto k : {"parameters","items"}) {
                auto field=doc->find(k);
                if (!field) continue;
                if (field->is_object()) needsComponents |= !field->object().empty();
                else if (!(field->is_array() && field->array().empty())) return false;
            }
            if (auto hidden=doc->find("hidden")) {
                if (!hidden->is_array()) return false;
                needsComponents |= !hidden->array().empty();
            }
            auto base=doc->find("model");
            if (!base || !base->is_string() || !(model=modelKey(base->string()))) return false;
        } else if (schema!=1 || parts!=1) return false;
        if (auto reported=d->find("runtime_model"); reported || d->find("runtime_revision")) {
            if (!obs || !reported || !reported->is_string()) return false;
            model=modelKey(reported->string());
            if (!model) {
                if (reported->string()!="unavailable") return false;
                model=std::numeric_limits<Id>::max();
            }
        }
        // Keep the observed base for this selection. A saved preference alone is
        // insufficient to substitute for a look whose components we cannot render.
        if (needsComponents && !obs) model=std::numeric_limits<Id>::max();
        Selection next{selection,rev,model,obs};
        if (it!=selected.end()) {
            next.held=it->second.held;
            next.since=it->second.since;
        }
        if (model && model!=std::numeric_limits<Id>::max() && obs) {
            next.held=model;  // observed and drawable: the body to hold through the next gap
            next.since=0;
        } else if (next.held && !next.since) {
            next.since=nowMs ? nowMs : 1;
        }
        selected[key]=next;
        return true;
    }
};
}
