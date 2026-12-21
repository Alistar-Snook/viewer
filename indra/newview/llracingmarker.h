/**
 * @file llracingmarker.h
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

#ifndef LL_LLRACINGMARKER_H
#define LL_LLRACINGMARKER_H

// Racing marker: an optional on-screen overlay for vehicle races and similar
// events. For every avatar within a configurable range it can draw
//  - a label with the avatar name and the distance,
//  - a fading trail showing where the avatar has just been,
//  - an arrow at the screen edge pointing at avatars that are not on screen.
// It is meant for third person and mouselook.
// Everything is controlled by the RacingMarker* settings, the overlay is off by default.
class LLRacingMarker
{
public:
    // Draws the overlay; call once per frame while the UI is being drawn.
    static void draw();
};

#endif // LL_LLRACINGMARKER_H
