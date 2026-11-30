/*
 * Drawing helpers of the panel: the station's panel colours (rows 0..15 glow yellow, the rest cyan, tools/screens.py),
 * SVG elements, text in the panel's monospace font placed by the top of its capitals as oled_text() places it, and the
 * station's icons (fw/app/icons.h) as pixels.
 */

export const W = 360;                   /* the panel, CSS px at a 360 px wide phone */
export const H = 340;
export const BAND = 64;                 /* the yellow band, the station's rows 0..15 */
export const YELLOW = '#ffdc28';
export const CYAN = '#46c8ff';
export const DARK = '#080808';

const NS = 'http://www.w3.org/2000/svg';
const ADVANCE = 0.6;                    /* a monospace font's advance, em */
const CAP = 0.72;                       /* its capital and digit height, em */

export function el(tag, attrs = {}, children = []) {
    const e = document.createElementNS(NS, tag);

    for (const [k, v] of Object.entries(attrs)) {
        if (v !== null && v !== undefined) {
            e.setAttribute(k, v);
        }
    }
    e.append(...children);
    return e;
}

export function textWidth(s, size) {
    return s.length * size * ADVANCE;
}

export function capHeight(size) {
    return size * CAP;
}

/*
 * Text s with the top of its capitals and digits at top; anchor start, middle or end. clear: a dark edge around the
 * letters, so that text over a drawing stands apart (oled_text_clear_around()).
 */
export function text(x, top, s, size, fill, anchor = 'start', clear = false) {
    return el('text', {
        x, y: top + size * CAP, 'font-size': size, fill, 'text-anchor': anchor,
        class: clear ? 'clear' : null,
    }, [s]);
}

export function rect(x, y, w, h, attrs) {
    return el('rect', { x, y, width: w, height: h, ...attrs });
}

export function line(x1, y1, x2, y2, stroke, width, attrs = {}) {
    return el('line', { x1, y1, x2, y2, stroke, 'stroke-width': width, ...attrs });
}

/* The station's icons: width, height and rows, bit i of a row its column i. */
const ICONS = {
    bt: [5, [0x004, 0x00c, 0x015, 0x00e, 0x004, 0x00e, 0x015, 0x00c, 0x004]],
    bolt: [5, [0x018, 0x00c, 0x006, 0x01f, 0x00c, 0x006, 0x003, 0x001]],
    rest: [10, [0x01f, 0x008, 0x004, 0x1e2, 0x09f, 0x040, 0x1e0, 0x000]],
    flame: [7, [0x008, 0x018, 0x01c, 0x05e, 0x07e, 0x077, 0x063, 0x063, 0x036]],
    check: [7, [0x040, 0x060, 0x031, 0x01b, 0x00e, 0x004]],
    dock: [9, [0x0c0, 0x060, 0x030, 0x018, 0x10d, 0x105, 0x101, 0x183, 0x0fe]],
    arrowDn: [5, [0x01f, 0x00e, 0x004]],
    arrowR: [3, [0x001, 0x003, 0x007, 0x003, 0x001]],
    deg: [4, [0x006, 0x009, 0x009, 0x006]],
};

export function iconSize(name, px) {
    const [w, rows] = ICONS[name];

    return { w: w * px, h: rows.length * px };
}

/* The icon with its top left at x, y, each pixel px square. */
export function icon(name, x, y, px, fill) {
    const [w, rows] = ICONS[name];
    let d = '';

    rows.forEach((bits, r) => {
        for (let c = 0; c < w; c++) {
            if ((bits >> c) & 1) {
                let end = c;

                while (end + 1 < w && (bits >> (end + 1)) & 1) {
                    end++;
                }
                d += `M${x + c * px} ${y + r * px}h${(end - c + 1) * px}v${px}h${-(end - c + 1) * px}z`;
                c = end;
            }
        }
    });
    return el('path', { d, fill });
}

/* The patterns: a checker of the cyan (the station's dither and hatching) and the same as a mask. */
export function defs() {
    const checker = (id, fill) => el('pattern', { id, width: 4, height: 4, patternUnits: 'userSpaceOnUse' }, [
        rect(0, 0, 2, 2, { fill }), rect(2, 2, 2, 2, { fill }),
    ]);

    return el('defs', {}, [
        checker('dither', CYAN),
        checker('dither-white', '#fff'),
        el('mask', { id: 'dither-mask' }, [rect(0, 0, W, H, { fill: 'url(#dither-white)' })]),
        el('pattern', { id: 'rows', width: 4, height: 4, patternUnits: 'userSpaceOnUse' }, [
            rect(0, 0, 4, 2, { fill: CYAN }),
        ]),
    ]);
}
