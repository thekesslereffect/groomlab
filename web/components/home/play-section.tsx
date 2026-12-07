// SPDX-License-Identifier: Apache-2.0
import { Reveal } from '@/components/reveal';
import { BrushIcon, brushTitle, NodeGlyph } from '@/components/tool-icon';
import { cn } from '@/lib/cn';
import { nodeTitle } from '@/lib/nodes';

/*
 * How a groom is made, in words (the graph below is the hands-on part): an artist shapes a few
 * hundred guides, the graph grows every strand between them, and nothing is ever baked. Three
 * steps, shape, style and detail, each with the tool's own icons: the brushes of Groom Tools in
 * their group colors, and the Graph Editor's quick node buttons in their category colors.
 */

type Tool = { kind: 'brush' | 'node'; name: string };

const steps: { title: string; text: string; lead: Tool; tools: Tool[] }[] = [
  {
    title: 'Shape',
    text: 'Comb a few hundred guides with brushes, or block out whole locks as tubes. They are the only curves you touch.',
    lead: { kind: 'brush', name: 'comb' },
    tools: ['draw', 'comb', 'smooth', 'twist', 'shape', 'cut'].map((name) => ({ kind: 'brush', name })),
  },
  {
    title: 'Style',
    text: 'The graph grows every strand between them, then clumps, curls and frizzes them. Each look is a node you can bypass or paint.',
    lead: { kind: 'node', name: 'Clump' },
    tools: ['Scatter', 'Interpolate', 'Clump', 'Curl', 'Noise'].map((name) => ({ kind: 'node', name })),
  },
  {
    title: 'Detail',
    text: 'Density, flyaways, width and melanin are sliders on live strands, from a 100k preview to the millions you render.',
    lead: { kind: 'node', name: 'HairColor' },
    tools: ['Length', 'Width', 'HairColor', 'Map', 'Expression'].map((name) => ({ kind: 'node', name })),
  },
];

function ToolGlyph({ tool, className }: { tool: Tool; className?: string }) {
  return tool.kind === 'brush' ? <BrushIcon name={tool.name} className={className} /> : <NodeGlyph type={tool.name} className={className} />;
}

const label = (t: Tool) => (t.kind === 'brush' ? brushTitle(t.name) : nodeTitle(t.name));

export function PlaySection() {
  return (
    <section id="how" aria-labelledby="how-title" className="relative">
      <div className="wrap-wide border-t border-white/[0.08] py-[clamp(4rem,2.5rem+4vw,6.5rem)]">
        <div className="grid gap-12 lg:grid-cols-[minmax(0,1fr)_minmax(0,1.15fr)] lg:gap-16">
          <Reveal>
            <h2 id="how-title" className="display t-section">
              Comb a few guides.
              <br />
              <span className="text-gl-ink-3">Grow a whole groom.</span>
            </h2>
            <p className="mt-6 max-w-[34rem] text-[17px] leading-relaxed text-gl-ink-2">
              You never place a hundred thousand hairs by hand. You shape the few that matter, and GroomLab fills in the
              rest. Nothing is baked: change a guide next week, or a slider the night before delivery, and every strand
              follows.
            </p>
          </Reveal>
          <Reveal delay={120}>
            <ol className="grid gap-8 sm:gap-0">
              {steps.map((s, i) => (
                <li
                  key={s.title}
                  className={cn('grid grid-cols-[auto_minmax(0,1fr)] gap-x-5 sm:py-6', i > 0 && 'sm:border-t sm:border-white/[0.09]')}
                >
                  <span aria-hidden="true" className="grid size-11 place-items-center rounded-[10px] border border-white/[0.08] bg-[#1C1D21] text-[#F2F2F5]">
                    <ToolGlyph tool={s.lead} className={s.lead.kind === 'brush' ? 'size-8' : 'size-6'} />
                  </span>
                  <div>
                    <h3 className="flex items-baseline gap-3 text-[21px] font-semibold tracking-tight text-gl-ink">
                      <span className="font-mono text-[12px] font-normal text-gl-ink-3">0{i + 1}</span>
                      {s.title}
                    </h3>
                    <p className="mt-2 text-[15px] leading-relaxed text-gl-ink-2">{s.text}</p>
                    <ul className="mt-3 flex flex-wrap gap-1.5" aria-label={`${s.title} tools`}>
                      {s.tools.map((t) => (
                        <li
                          key={t.name}
                          title={label(t)}
                          className="flex h-7 items-center gap-1.5 rounded-[7px] border border-white/[0.07] bg-[#16181d] pr-2.5 pl-1.5 text-[12px] text-gl-ink-2"
                        >
                          <ToolGlyph tool={t} className={t.kind === 'brush' ? 'size-5 text-[#F2F2F5]' : 'size-4'} />
                          {label(t)}
                        </li>
                      ))}
                    </ul>
                  </div>
                </li>
              ))}
            </ol>
          </Reveal>
        </div>
      </div>
    </section>
  );
}
