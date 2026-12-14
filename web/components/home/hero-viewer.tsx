// SPDX-License-Identifier: Apache-2.0
'use client';
import { HERO_GROOM } from './engine-grooms';
import { StrandViewport } from './strand-viewport';

/*
 * The hero's ball of curls: big, in 3D, standing on the page with no frame, grown once by the
 * GroomLab engine in the browser (webhero.groom, as groomed in Maya). It turns slowly on its own; a
 * drag turns it by hand.
 */

const engine = { source: HERO_GROOM };

export function HeroViewer() {
  return (
    <div className="relative h-[min(104vw,460px)] sm:h-[clamp(460px,52vw,560px)] lg:h-[clamp(520px,44vw,640px)]">
      <StrandViewport
        pitch={0.14}
        fill={1}
        yaw={2.45}
        spin={0.25}
        skin={[0.17, 0.16, 0.16]}
        framing={[[0, 0, 0], 1.75]}
        engine={engine}
        label="A ball of brown curls in 3D; drag to turn it"
      />
    </div>
  );
}
