// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* iDrive 8: the cluster (an IC box) asks for CarPlay's cluster stream and
 * draws the map itself once the patch makes CarPlay offer it (patch/PATCH.md
 * "carplay.conf"), so this service never draws on the cluster there. It
 * joins the same AVB stream as one more receiver, as on iDrive 7, decodes it
 * and shows the map on the HUD only. A receiver only listens: the stream is
 * started, sized and stopped by the cluster's requests alone.
 *
 * The stream is the cluster display carplay.conf gives CarPlay, 1920x900,
 * whatever layout the cluster asks for (a layout moves the phone's view
 * area inside it, never the picture's size). id8_src_crop takes the part
 * the HUD shows, 916x526 at 502,192, the HUD's shape (353x203): it holds
 * the display's safe area, where the phone keeps its position marker and
 * cards, both in /etc/carplay.conf (612x526 at 514,192) and in M cars'
 * /etc/carplay_bmw_m.conf road layouts (612x526 or 612x382 at 794,192 or
 * 794,336), with the map around it. VPP scales it to id8_tex_size, 612x352,
 * the HUD's shape again; the HUD map is scaled from there to the size
 * shown. A picture of another size is shown whole.
 *
 * The status's cluster part reads as the cluster's own map (state
 * "native", "Shown by the cluster", BMW's turn box not held); its HUD part
 * is the HUD feed's, as on iDrive 7. */
#ifndef WOC_ID8_HUD_H
#define WOC_ID8_HUD_H

#include "map_feed.h"

namespace woc {

/* s as the app reads it on iDrive 8: the cluster's part the cluster's own
 * map, the HUD's part left as it is but for its default size, iDrive 8's
 * widest also while the renderer is not connected. */
inline void native_cluster(FeedStatus *s)
{
    s->state = "native";
    s->reason = "Shown by the cluster";
    s->stream_reason = false;
    s->target.clear();
    s->page.clear();
    s->cluster = true;
    s->guide_disabled = true;
    s->hosted = false;
    s->hud_standard_pct = kHudMaxPct;
}

}  // namespace woc

#endif
