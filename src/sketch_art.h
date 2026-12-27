/* sketch.art: what the flower is drawn with, from sketchbook pages; made by tools outside this repo. After its first 8 bytes: outlines
 * (64 points each, 16-bit); ways of hatching, as each stroke's gap, lean, bend, length and six widths (a byte each); textures in 16
 * shades, two to a byte: patches, small drawings, washes, paper grain, drawings for the middle, lettering, the timbres'; paint, RGB565 */
#pragma once
#define NSH 132 /* outlines */
#define NEWSH 59 /* the last of them: from the more recent work */
#define NHAND 36 /* and of those: followed by hand */
#define NHATCH 24
#define NTX 200 /* patches */
#define NEWTX 120 /* the last of them: from the more recent work */
#define NDET 36
#define NWASH 16
#define NCTR 15
#define NGRAF 20
#define NPAINT 40
