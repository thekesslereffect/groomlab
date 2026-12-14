// SPDX-License-Identifier: Apache-2.0
import type { CSSProperties } from 'react';
import { BrushIcon, brushTitle, NodeGlyph, ToolIcon } from '@/components/tool-icon';
import { nodeTitle } from '@/lib/nodes';

/*
 * How a groom is made, in words, with the tool turning around them: three orbits, one per step,
 * arching over the text. Shape (the brushes of Groom Tools in their group colors), Style (the
 * Graph Editor's node glyphs in their category colors) and Detail (the params and panels), unlabeled. Each
 * orbit turns its own way; below the horizon its icons fade out, so the orbits read as
 * half circles. All decoration (aria-hidden): the words carry the meaning. With reduced motion
 * the orbits hold still.
 */

type Icon = { kind: 'brush' | 'node' | 'ui'; name: string };

const brush = (name: string): Icon => ({ kind: 'brush', name });
const node = (name: string): Icon => ({ kind: 'node', name });
const ui = (name: string): Icon => ({ kind: 'ui', name });

/** Inner to outer: radius (px at full size), seconds per turn, direction, its name and icons. */
const orbits: { r: number; dur: number; reverse?: boolean; label: string; icons: Icon[] }[] = [
  {
    r: 360,
    dur: 90,
    label: 'Shape',
    icons: ['comb', 'draw', 'smooth', 'twist', 'shape', 'cut', 'place', 'part', 'lift', 'attract'].map(brush),
  },
  {
    r: 480,
    dur: 120,
    reverse: true,
    label: 'Style',
    icons: [node('Scatter'), node('Interpolate'), node('Clump'), node('Curl'), node('Noise'), ui('tube'), node('Expression'), ui('graph'), ui('cards'), ui('spline'), ui('layers'), node('Map')],
  },
  {
    r: 600,
    dur: 160,
    label: 'Detail',
    icons: [node('Length'), node('Width'), node('HairColor'), ui('sliders'), ui('swatch'), ui('camera'), ui('eye'), ui('sun'), ui('key'), ui('weight'), ui('segments'), ui('export'), ui('frame'), ui('guides')],
  },
];

const title = (i: Icon) => (i.kind === 'brush' ? brushTitle(i.name) : i.kind === 'node' ? nodeTitle(i.name) : i.name);

function Glyph({ icon }: { icon: Icon }) {
  if (icon.kind === 'brush') return <BrushIcon name={icon.name} className="size-[calc(var(--box)*0.66)] text-[#F2F2F5]" />;
  if (icon.kind === 'node') return <NodeGlyph type={icon.name} className="size-[calc(var(--box)*0.46)]" />;
  return <ToolIcon name={icon.name} className="size-[calc(var(--box)*0.46)] text-[#BEC3CB]" />;
}

export function PlaySection() {
  return (
    <section id="how" aria-labelledby="how-title" className="orbit-stage relative overflow-hidden border-t border-white/[0.06]">
      {/* The orbits: centered under the text, the upper halves showing. */}
      <div aria-hidden="true" className="orbits absolute inset-0">
        {orbits.map((o) => (
          <div key={o.label}>
            <span className="orbit-ring" style={{ '--r': o.r } as CSSProperties} />
            <div className={o.reverse ? 'orbit orbit-reverse' : 'orbit'} style={{ '--dur': `${o.dur}s` } as CSSProperties}>
              {o.icons.map((icon, i) => {
                const a = (360 / o.icons.length) * i;
                return (
                  <span
                    key={`${icon.kind}:${icon.name}`}
                    className="orbit-slot"
                    style={{ '--a': `${a}deg`, '--r': o.r } as CSSProperties}
                    title={title(icon)}
                  >
                    <span className="orbit-icon">
                      <Glyph icon={icon} />
                    </span>
                  </span>
                );
              })}
            </div>
          </div>
        ))}
      </div>

      <div className="orbit-text relative z-10 mx-auto max-w-[44rem] px-[var(--gutter)] text-center">
        <h2 id="how-title" className="display t-section">
          Comb a few guides.
          <br />
          <span className="text-gl-ink-3">Grow a whole groom.</span>
        </h2>
        <p className="mx-auto mt-5 max-w-[30rem] text-[17px] leading-relaxed text-gl-ink-2">
          Shape the few guides that matter. GroomLab grows every strand between them, and nothing is baked.
        </p>
      </div>
    </section>
  );
}
