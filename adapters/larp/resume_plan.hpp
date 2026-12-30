#pragma once
// Where an admitted player comes back after the game took its body away for a moment (0.2.43 owner's live test:
// F8 > Online > Character > Edit Appearance, another person, Save: the game moves control into the new person
// (_CHANGE_PLAYER_PED), SixM's observation is suspended and resumed where the player stands (C016). The server refused
// that resume twice ("model report declined": the new person's report before the server took the save, or a position
// the server did not expect), and the client then gave the resume up and placed the player at the spawn offer's target:
// the marina, far from where they stood.
// Now a refused resume is asked again up to resumeTries times (3 s apart: a save the server takes a moment over is
// accepted then), then the player is placed back at the anchor (the server's own last position of them, else where the
// game last had them before the suspension: within the server's resume radius by construction), up to anchorTries times;
// only after all that is the spawn offer's target used, as before. A new spawn offer (the server's decision: a death, a
// new character) always wins. Pure: tests in core-tests (resume-plan).
#include "shared/types.hpp"
#include <optional>

namespace sixm::larp {

class ResumePlan {
  public:
    static constexpr unsigned resumeTries = 4, anchorTries = 2;
    enum class Next { resume, anchor, spawn };
    /// The body went away while admitted; `anchor`: where the server last had the player (server frame), if known.
    void suspended(std::optional<Pose> anchor) {
        anchor_ = anchor;
        resumeDeclines_ = anchorDeclines_ = 0;
        anchoring_ = false;
    }
    /// The server refused a runtime-ready: what to try next.
    Next declined() {
        if (!anchoring_) {
            if (++resumeDeclines_ < resumeTries) return Next::resume;
            if (anchor_) {
                anchoring_ = true;
                return Next::anchor;
            }
            return Next::spawn;
        }
        if (++anchorDeclines_ < anchorTries) return Next::anchor;
        anchoring_ = false;
        anchor_.reset();
        return Next::spawn;
    }
    /// A new spawn offer from the server: its target is used (the plan is over).
    void newOffer() {
        anchoring_ = false;
        anchor_.reset();
        resumeDeclines_ = anchorDeclines_ = 0;
    }
    /// The player was admitted again.
    void admitted() { anchoring_ = false; }
    bool resuming() const { return !anchoring_ && resumeDeclines_ < resumeTries; }
    bool anchoring() const { return anchoring_ && anchor_.has_value(); }
    const std::optional<Pose> &anchor() const { return anchor_; }
    unsigned resumeDeclines() const { return resumeDeclines_; }

  private:
    std::optional<Pose> anchor_;
    unsigned resumeDeclines_{}, anchorDeclines_{};
    bool anchoring_{};
};

}  // namespace sixm::larp
