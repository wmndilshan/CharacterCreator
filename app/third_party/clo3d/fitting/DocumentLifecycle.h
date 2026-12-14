#pragma once
// Document lifecycle rules shared by every front end that holds an open garment document (phase 14;
// PHASE_14_IMPLEMENTATION_REPORT.md, OUTFIT_DOCUMENT_ARCHITECTURE.md section I).
//
// Two pieces, both free of UI and threads so they can be tested deterministically:
//
// 1. buildKey(doc): the part of a document that determines the built and fitted 3D result. Two documents with the
//    same key build the same cloth (same garments, construction parameters, placement, physical fabrics, simulation
//    settings, avatar); they may differ only in names, colours, textures, scene, metadata and history. The desktop
//    uses it to decide whether an installed fit still matches the open document (Undo of a rename keeps the fit;
//    Undo of a placement makes it out of date) and to reject background results built for another state.
//    Conservative by construction: only fields known to be render-only or bookkeeping are removed, everything else
//    stays in the key (an unknown field can make a fit look out of date, never wrongly current).
//
// 2. ReplacementGuard: the confirmation that protects unsaved edits from New / Open / any other replacement.
//    * A request on a document with unsaved changes never proceeds by itself: it becomes a pending confirmation
//      bound to the document state it was made for (DocStamp: replacement generation + edit epoch).
//    * Further requests while one is pending are refused (repeated clicks cannot authorize anything).
//    * Only an explicit decision resolves it: Cancel, Discard, or Save (performed by the owner). A decision taken for
//      a stamp that no longer matches the open document (it was edited, undone, saved or replaced since) is stale and
//      authorizes nothing.
//    * Discard yields a single-use authorization for exactly that stamp, consumed by the one replacement it allows.
#include "GarmentDocument.h"
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>

namespace clo3d::doc::lifecycle {

// ---- build key ---------------------------------------------------------------------------------------------------
namespace detail {
inline void stripPattern(nlohmann::json& p, const std::map<std::string, nlohmann::json>& physical) {
    if (!p.is_object()) return;
    p.erase("nextId");   // the next free id: affects later edits only
    if (p.contains("pieces"))
        for (auto& piece : p["pieces"]) {
            piece.erase("name");   // rename_piece is render-only
            if (piece.contains("fabricId") && piece["fabricId"].is_string()) {
                const std::string id = piece["fabricId"].get<std::string>();
                const auto it = physical.find(id);
                piece["fabricId"] = id.empty() ? nlohmann::json() : it != physical.end() ? it->second : nlohmann::json("missing:" + id);
            }
        }
}
}   // namespace detail

inline nlohmann::json buildKeyJson(const GarmentDocument& d) {
    nlohmann::json j = toJson(d);
    for (const char* k : {"documentId", "name", "revision", "appearance", "construction", "metadata", "revisionHistory", "scene"}) j.erase(k);
    if (j.contains("material")) j["material"].erase("presetDisplayName");
    // Fabric references resolve to the fabric's PHYSICAL description: visual properties, names and ids are render-only.
    std::map<std::string, nlohmann::json> physical;
    if (j.contains("fabrics"))
        for (const auto& f : j["fabrics"]) {
            nlohmann::json p = f.value("physical", nlohmann::json::object());
            p.erase("presetDisplayName");
            physical[f.value("id", std::string())] = p;
        }
    j.erase("fabrics");
    if (j.contains("pattern")) detail::stripPattern(j["pattern"], physical);
    if (j.contains("outfit")) {
        j["outfit"].erase("nextInstance");
        for (auto& inst : j["outfit"]["instances"]) {
            inst.erase("origin");   // provenance label ("style:jeans")
            const std::string fid = inst.value("fabricId", std::string());
            const auto it = physical.find(fid);
            inst["fabricId"] = fid.empty() ? nlohmann::json() : it != physical.end() ? it->second : nlohmann::json("missing:" + fid);
            if (inst.contains("garment")) {
                inst["garment"].erase("name");   // rename_garment is render-only
                if (inst["garment"].contains("pattern")) detail::stripPattern(inst["garment"]["pattern"], physical);
            }
        }
    }
    return j;
}
inline std::string buildKey(const GarmentDocument& d) { return buildKeyJson(d).dump(); }

// ---- replacement guard -------------------------------------------------------------------------------------------
// The open document state a decision applies to. generation changes when the document is replaced; epoch changes on
// every edit, undo, redo, save, load and replacement.
struct DocStamp {
    uint64_t generation = 0;
    uint64_t epoch = 0;
    bool operator==(const DocStamp& o) const { return generation == o.generation && epoch == o.epoch; }
    bool operator!=(const DocStamp& o) const { return !(*this == o); }
};

enum class Choice { Save, Discard, Cancel };

class ReplacementGuard {
public:
    enum class Admit { Proceed, NeedsConfirmation, AlreadyPending };
    struct Pending {
        std::string action;                      // what would replace the document ("New: tee + jeans", "Open <path>")
        DocStamp stamp;                          // the document state the confirmation was requested for
        uint64_t revision = 0;                   // for messages
        std::function<bool(std::string&)> run;   // performs the replacement once authorized
    };

    // Every replacement starts here. `dirty`: the open document has unsaved changes.
    Admit admit(const std::string& action, DocStamp now, uint64_t revision, bool dirty, std::function<bool(std::string&)> run) {
        if (!dirty) {
            pending_.reset();       // nothing to protect; an older request (made before a save) is obsolete
            auth_.reset();
            return Admit::Proceed;
        }
        if (auth_ && *auth_ == now) {   // the single-use authorization granted by Discard for exactly this state
            auth_.reset();
            return Admit::Proceed;
        }
        auth_.reset();
        if (pending_) return Admit::AlreadyPending;
        pending_ = Pending{action, now, revision, std::move(run)};
        return Admit::NeedsConfirmation;
    }

    bool hasPending() const { return pending_.has_value(); }
    const Pending* pending() const { return pending_ ? &*pending_ : nullptr; }
    bool pendingStale(DocStamp now) const { return pending_ && pending_->stamp != now; }

    // Takes the pending request out for resolution (the owner saves, authorizes or cancels).
    std::optional<Pending> take() {
        std::optional<Pending> p = std::move(pending_);
        pending_.reset();
        return p;
    }
    void restore(Pending p) { pending_ = std::move(p); }   // a Save that failed or needs a path: still pending
    void authorize(DocStamp now) { auth_ = now; }
    void clearAuthorization() { auth_.reset(); }
    void reset() { pending_.reset(); auth_.reset(); }

private:
    std::optional<Pending> pending_;
    std::optional<DocStamp> auth_;
};

}   // namespace clo3d::doc::lifecycle
