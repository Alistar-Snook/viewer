/**
 * @file llracingmarker.cpp
 * @brief Name/distance labels, trails and off-screen arrows for nearby avatars.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2026, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "llracingmarker.h"

#include <deque>
#include <map>
#include <set>

#include "llagent.h"
#include "llagentcamera.h"
#include "llavatarname.h"
#include "llavatarnamecache.h"
#include "llcallingcard.h"
#include "llfontgl.h"
#include "llrender.h"
#include "lltrans.h"
#include "lluicolortable.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerwindow.h"
#include "llvoavatarself.h"
#include "llworld.h"
#include "pipeline.h"

namespace
{
    struct TrailPoint
    {
        F64 mTime;
        LLVector3d mPos;
    };
    typedef std::deque<TrailPoint> trail_t;

    struct AvatarState
    {
        trail_t mTrail;
        // Name part of the label, rebuilt only when the settings change or the name arrives,
        // so that the string work is not repeated for every avatar on every frame.
        std::string mName;
        S32 mNameFormat = -1;
        S32 mNameMaxWidth = -1;
        bool mNameResolved = false;
    };
    std::map<LLUUID, AvatarState> sAvatars;

    // Values of the RacingMarkerMode setting
    enum EMode
    {
        MODE_OFF = 0,
        MODE_THIRD_PERSON = 1,
        MODE_THIRD_PERSON_AND_MOUSELOOK = 2
    };

    // Values of the RacingMarkerLabels setting
    enum ELabels
    {
        LABELS_OFF = 0,
        LABELS_DISTANCE = 1,
        LABELS_USERNAME = 2,
        LABELS_DISPLAY_NAME = 3
    };

    // Bits of the RacingMarkerExtras setting
    enum EExtras
    {
        EXTRA_TRAIL = 1,
        EXTRA_ARROWS = 2
    };

    // Off-screen arrow geometry, in UI pixels
    const F32 ARROW_EDGE_MARGIN = 30.f;     // distance between the arrow center and the screen edge
    const F32 ARROW_LABEL_OFFSET = 24.f;    // distance between the arrow center and its label
    const F32 ARROW_OUTLINE_SCALE = 1.3f;
    const F32 LABEL_SCREEN_PADDING = 4.f;   // minimum distance between a label and the screen edge

    // Label anchored above the head of an avatar that is on screen
    const F32 HEAD_HEIGHT = 1.f;            // meters above the avatar origin
    const S32 LABEL_GAP = 6;                // pixels

    // Trail samples are recorded at most this often (seconds)
    const F64 TRAIL_SAMPLE_INTERVAL = 0.1;
    // Two consecutive samples further apart than this (meters) are not joined: the avatar
    // teleported, or its position was only refreshed after a long time (distant avatars).
    const F32 TRAIL_MAX_JUMP = 50.f;

    // Draws a dart (an arrowhead with a notch in its tail) centered on (cx, cy)
    // and pointing along the unit vector 'dir'.
    void draw_dart(F32 cx, F32 cy, const LLVector2& dir, const LLColor4& color, F32 scale)
    {
        const LLVector2 perp(-dir.mV[VY], dir.mV[VX]);
        auto point = [&](F32 along, F32 side)
        {
            return LLVector2(cx + (dir.mV[VX] * along + perp.mV[VX] * side) * scale,
                             cy + (dir.mV[VY] * along + perp.mV[VY] * side) * scale);
        };
        const LLVector2 tip = point(14.f, 0.f);
        const LLVector2 wing_a = point(-10.f, 10.f);
        const LLVector2 notch = point(-3.f, 0.f);
        const LLVector2 wing_b = point(-10.f, -10.f);

        gGL.color4fv(color.mV);
        gGL.begin(LLRender::TRIANGLES);
        gGL.vertex2f(tip.mV[VX], tip.mV[VY]);
        gGL.vertex2f(wing_a.mV[VX], wing_a.mV[VY]);
        gGL.vertex2f(notch.mV[VX], notch.mV[VY]);

        gGL.vertex2f(tip.mV[VX], tip.mV[VY]);
        gGL.vertex2f(notch.mV[VX], notch.mV[VY]);
        gGL.vertex2f(wing_b.mV[VX], wing_b.mV[VY]);
        gGL.end();
    }

    // Builds "name, 12.3m" (or just the distance) for an avatar.
    std::string make_label(const LLUUID& id, AvatarState& state, F32 distance, S32 labels, S32 name_max_width)
    {
        const std::string distance_text = llformat("%.1fm", distance);
        if (labels == LABELS_DISTANCE)
        {
            return distance_text;
        }

        if (!state.mNameResolved || state.mNameFormat != labels || state.mNameMaxWidth != name_max_width)
        {
            std::string name;
            LLAvatarName avatar_name;
            const bool resolved = LLAvatarNameCache::get(id, &avatar_name);
            if (resolved)
            {
                name = (labels == LABELS_DISPLAY_NAME) ? avatar_name.getDisplayName(true)
                                                          : avatar_name.getUserName(true);
            }
            else
            {
                name = LLTrans::getString("Unknown");
            }

            // Very long names would take half the screen: cut them to a pixel width.
            if (name_max_width > 0)
            {
                LLWString wname = utf8str_to_wstring(name);
                const S32 fit = LLFontGL::getFontSansSerifBold()->maxDrawableChars(wname.c_str(), (F32)name_max_width);
                if (fit > 0 && fit < (S32)wname.length())
                {
                    wname = wname.substr(0, llmax(fit - 1, 1)) + LLWString(1, (llwchar)0x2026);  // ellipsis
                    name = wstring_to_utf8str(wname);
                }
            }
            state.mName = name;
            state.mNameFormat = labels;
            state.mNameMaxWidth = name_max_width;
            // Until the name arrives from the cache, ask again on the next frame.
            state.mNameResolved = resolved;
        }
        return state.mName + ", " + distance_text;
    }
}

// static
void LLRacingMarker::draw()
{
    static LLCachedControl<S32> mode(gSavedSettings, "RacingMarkerMode", MODE_OFF);
    static LLCachedControl<F32> range(gSavedSettings, "RacingMarkerRange", 300.f);
    static LLCachedControl<S32> labels(gSavedSettings, "RacingMarkerLabels", LABELS_USERNAME);
    static LLCachedControl<S32> name_max_width(gSavedSettings, "RacingMarkerNameMaxWidth", 180);
    static LLCachedControl<S32> extras(gSavedSettings, "RacingMarkerExtras", EXTRA_TRAIL | EXTRA_ARROWS);
    static LLCachedControl<F32> trail_seconds(gSavedSettings, "RacingMarkerTrailSeconds", 5.f);

    const bool show_labels = labels != LABELS_OFF;
    const bool show_trail = (extras & EXTRA_TRAIL) != 0;
    const bool show_arrows = (extras & EXTRA_ARROWS) != 0;
    const bool active = mode != MODE_OFF
        && gPipeline.hasRenderDebugFeatureMask(LLPipeline::RENDER_DEBUG_FEATURE_UI)
        && (mode == MODE_THIRD_PERSON_AND_MOUSELOOK || !gAgentCamera.cameraMouselook());
    if (!active)
    {
        if (!sAvatars.empty())
        {
            sAvatars.clear();
        }
        return;
    }

    static LLUIColor marker_color = LLUIColorTable::instance().getColor("RacingMarkerColor", LLColor4::cyan);
    static LLUIColor friend_color = LLUIColorTable::instance().getColor("RacingMarkerFriendColor", LLColor4::orange);
    static LLUIColor ahead_color = LLUIColorTable::instance().getColor("RacingMarkerAheadColor", LLColor4::white);

    const LLViewerCamera& camera = LLViewerCamera::instance();
    const F64 now = LLTimer::getElapsedSeconds();
    const LLVector3d my_pos = gAgent.getPositionGlobal();
    const LLVector3& cam_origin = camera.getOrigin();
    const LLVector3& cam_at = camera.getAtAxis();
    const LLVector3& cam_left = camera.getLeftAxis();
    const LLVector3& cam_up = camera.getUpAxis();
    const LLRect& view = gViewerWindow->getWorldViewRectScaled();
    const F32 center_x = (F32)view.getCenterX();
    const F32 center_y = (F32)view.getCenterY();
    const F32 half_width = llmax(view.getWidth() * 0.5f - ARROW_EDGE_MARGIN, 1.f);
    const F32 half_height = llmax(view.getHeight() * 0.5f - ARROW_EDGE_MARGIN, 1.f);
    const LLFontGL* font = LLFontGL::getFontSansSerifBold();

    uuid_vec_t avatars;
    std::vector<LLVector3d> positions;
    LLWorld::getInstance()->getAvatars(&avatars, &positions, my_pos, range);

    // The closest avatar in front of our own avatar gets a highlighted label. The direction is
    // the one our avatar faces, not the camera's and not the agent's look frame: in third person
    // the camera may look anywhere, and while sitting (e.g. in a vehicle) the look frame does not
    // follow the rotation of the seat.
    LLVector3 my_at = gAgent.getAtAxis();
    if (isAgentAvatarValid())
    {
        my_at = LLVector3::x_axis * gAgentAvatarp->getRenderRotation();
    }
    LLUUID ahead_id;
    F32 ahead_distance = F32_MAX;
    for (size_t i = 0; i < avatars.size(); ++i)
    {
        if (avatars[i] == gAgentID || positions[i].isNull())
        {
            continue;
        }
        const LLVector3 delta(positions[i] - my_pos);
        const F32 distance = delta.magVec();
        if (distance > 0.1f && (delta * my_at) > 0.f && distance < ahead_distance)
        {
            ahead_distance = distance;
            ahead_id = avatars[i];
        }
    }

    std::set<LLUUID> seen;
    for (size_t i = 0; i < avatars.size(); ++i)
    {
        const LLUUID& id = avatars[i];
        if (id == gAgentID || positions[i].isNull())
        {
            continue;
        }
        seen.insert(id);

        const LLVector3d& target_global = positions[i];
        const LLVector3 target = gAgent.getPosAgentFromGlobal(target_global);
        const bool is_ahead = (id == ahead_id);
        const bool is_friend = LLAvatarTracker::instance().isBuddy(id);
        LLColor4 color = is_friend ? friend_color.get() : marker_color.get();
        if (is_ahead)
        {
            color = ahead_color.get();
        }

        AvatarState& state = sAvatars[id];
        trail_t& trail = state.mTrail;
        if (show_trail)
        {
            if (trail.empty() || now - trail.back().mTime > TRAIL_SAMPLE_INTERVAL)
            {
                trail.push_back({ now, target_global });
            }
            while (!trail.empty() && now - trail.front().mTime > trail_seconds)
            {
                trail.pop_front();
            }
        }
        else
        {
            trail.clear();
        }

        if (show_trail && trail.size() > 1)
        {
            // One draw call per avatar: all segments go into a single batch.
            gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
            gGL.begin(LLRender::LINES);
            LLCoordGL prev_pt;
            bool prev_ok = false;
            for (size_t t = 0; t < trail.size(); ++t)
            {
                LLCoordGL pt;
                const bool ok = camera.projectPosAgentToScreen(gAgent.getPosAgentFromGlobal(trail[t].mPos), pt, false);
                const bool jumped = t > 0 && (trail[t].mPos - trail[t - 1].mPos).magVec() > TRAIL_MAX_JUMP;
                if (ok && prev_ok && !jumped)
                {
                    // Older parts of the trail fade out.
                    const F32 age = (F32)((now - trail[t].mTime) / llmax((F64)trail_seconds, 0.1));
                    LLColor4 segment_color = color;
                    segment_color.mV[VALPHA] = llclamp(1.f - age, 0.1f, 1.f);
                    gGL.color4fv(segment_color.mV);
                    gGL.vertex2i(prev_pt.mX, prev_pt.mY);
                    gGL.vertex2i(pt.mX, pt.mY);
                }
                prev_pt = pt;
                prev_ok = ok;
            }
            gGL.end();
        }

        std::string label;
        if (show_labels)
        {
            label = make_label(id, state, (F32)(target_global - my_pos).magVec(), labels, name_max_width);
        }

        // On screen: the label floats just above the head.
        LLCoordGL head_pt;
        if (camera.projectPosAgentToScreen(target + LLVector3(0.f, 0.f, HEAD_HEIGHT), head_pt, false))
        {
            if (!label.empty())
            {
                font->renderUTF8(label, 0, head_pt.mX, head_pt.mY + LABEL_GAP, color,
                                 LLFontGL::HCENTER, LLFontGL::BOTTOM,
                                 is_ahead ? LLFontGL::BOLD : LLFontGL::NORMAL, LLFontGL::DROP_SHADOW_SOFT);
            }
            continue;
        }
        if (!show_arrows)
        {
            continue;
        }

        // Off screen (to the sides, above/below or behind the camera): a dart at the
        // screen edge points at the avatar. Direction in screen space, y pointing up.
        const LLVector3 to_target = target - cam_origin;
        LLVector2 dir(-(to_target * cam_left), to_target * cam_up);
        if ((to_target * cam_at) > 0.f)
        {
            // In front of the camera but outside the view: use the real projection.
            LLCoordGL pt;
            camera.projectPosAgentToScreen(target, pt, false);
            dir.set((F32)pt.mX - center_x, (F32)pt.mY - center_y);
        }
        const F32 length = dir.length();
        if (length < 0.001f)
        {
            // Straight behind the camera: point downwards.
            dir.set(0.f, -1.f);
        }
        else
        {
            dir /= length;
        }

        // Intersection of the ray from the screen center with the inset screen rectangle.
        F32 scale = F32_MAX;
        if (llabs(dir.mV[VX]) > 0.0001f)
        {
            scale = llmin(scale, half_width / llabs(dir.mV[VX]));
        }
        if (llabs(dir.mV[VY]) > 0.0001f)
        {
            scale = llmin(scale, half_height / llabs(dir.mV[VY]));
        }
        const F32 ax = center_x + dir.mV[VX] * scale;
        const F32 ay = center_y + dir.mV[VY] * scale;

        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
        draw_dart(ax, ay, dir, LLColor4(0.f, 0.f, 0.f, 0.6f), ARROW_OUTLINE_SCALE);
        draw_dart(ax, ay, dir, color, 1.f);

        if (!label.empty())
        {
            // Put the label on the inner side of the arrow, away from the screen edge.
            const bool on_side = llabs(dir.mV[VX]) * half_height >= llabs(dir.mV[VY]) * half_width;
            if (on_side)
            {
                const bool on_left = dir.mV[VX] < 0.f;
                font->renderUTF8(label, 0,
                                 (S32)(on_left ? ax + ARROW_LABEL_OFFSET : ax - ARROW_LABEL_OFFSET), (S32)ay, color,
                                 on_left ? LLFontGL::LEFT : LLFontGL::RIGHT, LLFontGL::VCENTER,
                                 LLFontGL::NORMAL, LLFontGL::DROP_SHADOW_SOFT);
            }
            else
            {
                const bool on_top = dir.mV[VY] > 0.f;
                // Near the corners a centered label would be cut by the screen edge.
                const F32 half_text = font->getWidthF32(label) * 0.5f + LABEL_SCREEN_PADDING;
                const F32 min_x = (F32)view.mLeft + half_text;
                const F32 label_x = llclamp(ax, min_x, llmax(min_x, (F32)view.mRight - half_text));
                font->renderUTF8(label, 0,
                                 (S32)label_x, (S32)(on_top ? ay - ARROW_LABEL_OFFSET : ay + ARROW_LABEL_OFFSET), color,
                                 LLFontGL::HCENTER, LLFontGL::VCENTER,
                                 LLFontGL::NORMAL, LLFontGL::DROP_SHADOW_SOFT);
            }
        }
    }

    // Forget the trails of avatars that left the range.
    for (auto it = sAvatars.begin(); it != sAvatars.end();)
    {
        it = seen.count(it->first) ? std::next(it) : sAvatars.erase(it);
    }
}
