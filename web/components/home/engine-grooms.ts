// SPDX-License-Identifier: Apache-2.0
/*
 * The home page's real grooms, evaluated in the browser by the engine built to WebAssembly
 * (home-engine.ts, loaded lazily): the hero's ball of curls (webhero.groom, groomed in Maya and
 * exported as it is). Small and dependency free, so the page can draw before the engine has loaded.
 */

/** What a viewer asks of the engine: a groom, and how many strands it shows. */
export interface EngineSource {
  /** The .groom's URL. */
  url: string;
  /** Its slot in the page's one engine (one groom per slot). */
  slot: string;
  /** The groom's strands at full density (the generator's count): the preview density is a share of it. */
  fullStrands: number;
  /** About how many strands the viewer draws (desktop; phones take ~half). */
  strands: number;
  /** A param scaling the strand count (Scatter's density) and its value in the file: the count follows it, up to `maxStrands`. */
  densityParam?: [string, number];
  /** The most strands the viewer draws whatever that param says. */
  maxStrands?: number;
  /**
   * The groom's space to the viewers' (groom space: the Manny head about 2 across, centered): its
   * center and scale. Default: the Manny head's, in centimetres.
   */
  space?: { center: [number, number, number]; scale: number };
  /** Draws the bare Manny head until the engine's scalp comes (default); false for a groom on another mesh. */
  bareHead?: boolean;
}

/** What the page sets on a groom: param values ("param:<node>.<param>") and bypassed nodes (by name). */
export interface EngineEdits {
  params?: Record<string, number>;
  bypass?: Record<string, boolean>;
}

/** The hero: a ball of brown curls on a 5 cm sphere (webhero.groom), scaled to about the head's size. */
export const HERO_GROOM: EngineSource = {
  url: '/samples/webhero.groom',
  slot: 'hero',
  fullStrands: 46595,
  strands: 22000,
  space: { center: [0, 0, 0], scale: 0.17 },
  bareHead: false,
};
