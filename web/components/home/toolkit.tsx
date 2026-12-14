// SPDX-License-Identifier: Apache-2.0
import Link from 'next/link';
import type { ReactNode } from 'react';
import { Reveal } from '@/components/reveal';
import { category, type Category } from './graph-theme';
import { SectionHead } from './section-node';
import { BrushIcon, NodeGlyph, ToolIcon } from '@/components/tool-icon';
import { BraidArt, BrushArt, CardsArt, FeathersArt, ImportArt, PaintArt, ScriptArt, SimulateArt, TubeArt } from './toolkit-art';

/*
 * The toolkit, laid out like the Graph Editor's node palette: each tool is a node card with its
 * category's header (with the tool's own icon for it), its ports, a small scene drawn in code, and
 * where to read more.
 */

type Glyph = { brush?: string; node?: string; ui?: string };

const tools: { cat: Category; node: string; glyph: Glyph; title: string; text: string; href: string; art: ReactNode }[] = [
  {
    cat: 'Shape',
    node: 'Groom by hand',
    glyph: { brush: 'comb' },
    title: 'Brush the guides. The hair follows.',
    text: 'Comb the guides with brushes and the hair follows, live.',
    href: '/docs/guides-and-brushes',
    art: <BrushArt />,
  },
  {
    cat: 'Fields',
    node: 'Paint anything',
    glyph: { brush: 'paint' },
    title: 'Paint any parameter.',
    text: 'Right-click any parameter and paint it on the scalp.',
    href: '/docs/painting-maps',
    art: <PaintArt />,
  },
  {
    cat: 'Fields',
    node: 'Script nodes',
    glyph: { node: 'Expression' },
    title: 'Write the node you need.',
    text: 'SeExpr-style expressions on any parameter, and script nodes that run per strand and per point, with neighbor queries. Each is one .glnode file to share.',
    href: '/docs/custom-nodes#script-nodes',
    art: <ScriptArt />,
  },
  {
    cat: 'Grow',
    node: 'Tube guides',
    glyph: { brush: 'shape' },
    title: 'Shape whole locks.',
    text: 'Every guide has a tube. Shape it and its strands stay inside to the tip: anime hair, locks and spikes with no mesh to model.',
    href: '/docs/guides-and-brushes#tube-guides',
    art: <TubeArt />,
  },
  {
    cat: 'Look',
    node: 'Braids and buns',
    glyph: { node: 'Clump' },
    title: 'Braids, buns and locks.',
    text: 'Braid weaves the guides into plaits, Bun coils them up, and Clump gathers locks around their centers with soft borders.',
    href: '/docs/node-graph#clump',
    art: <BraidArt />,
  },
  {
    cat: 'Games',
    node: 'Cards',
    glyph: { ui: 'cards' },
    title: 'From groom to game engine.',
    text: 'Cards baked from your own strands, with LODs and texture maps, ready for Unreal, Unity and glTF.',
    href: '/docs/game-export',
    art: <CardsArt />,
  },
  {
    cat: 'Motion',
    node: 'Simulate',
    glyph: { ui: 'play' },
    title: 'Hair that moves.',
    text: 'Wind and Jiggle for procedural motion, the Simulate node for the guides, and grooms that follow the scalp.',
    href: '/docs/motion-and-simulation',
    art: <SimulateArt />,
  },
  {
    cat: 'Feathers',
    node: 'Feathers',
    glyph: { ui: 'pen' },
    title: 'Fur, feathers and scales.',
    text: 'Feathers grown from shafts and layered with Plume, flow fields for short fur, and scales placed by strands.',
    href: '/docs/fur-and-feathers',
    art: <FeathersArt />,
  },
  {
    cat: 'Sources',
    node: 'Bring your grooms',
    glyph: { ui: 'file' },
    title: 'Start from XGen, Yeti or Houdini.',
    text: 'XGen and Yeti grooms come in as GroomLab graphs with their maps, and guides simulated in Houdini drive the groom through a Guide Cache.',
    href: '/docs/importing',
    art: <ImportArt />,
  },
];

function CardGlyph({ glyph }: { glyph: Glyph }) {
  if (glyph.brush) return <BrushIcon name={glyph.brush} className="-my-1 size-6 text-[#F2F2F5]" />;
  if (glyph.node) return <NodeGlyph type={glyph.node} tinted={false} className="size-[18px]" />;
  return <ToolIcon name={glyph.ui!} className="size-[18px]" />;
}

export function Toolkit() {
  return (
    <section id="features" aria-labelledby="features-title" className="section-y">
      <div className="wrap">
        <SectionHead
          id="features-title"
          cat="Look"
          index="02"
          icon="tools"
          tag="Toolkit"
          title="Everything a groom needs."
          muted="Nothing it doesn't."
          lede={<p>Guides you shape by hand, a graph that grows the strands from them, and the tools around both.</p>}
        />
        <ul className="mt-14 grid gap-5 sm:mt-16 sm:grid-cols-2 lg:grid-cols-3">
          {tools.map((t, i) => (
            <li key={t.node}>
              <Reveal delay={(i % 3) * 80} className="h-full">
                <ToolCard {...t} />
              </Reveal>
            </li>
          ))}
        </ul>
      </div>
    </section>
  );
}

function ToolCard({ cat, node, glyph, title, text, href, art }: (typeof tools)[number]) {
  const c = category[cat];
  return (
    <article className="tool-card group relative flex h-full flex-col">
      <div className="flex h-10 items-center gap-2 rounded-[12px] px-3" style={{ background: c.hue, color: c.on }}>
        {glyph.brush ? (
          <span className="grid size-7 place-items-center rounded-[7px] bg-[#1C1D21]">
            <CardGlyph glyph={glyph} />
          </span>
        ) : (
          <CardGlyph glyph={glyph} />
        )}
        <span className="text-[13px] font-semibold">
          {node}
        </span>
        <span className="ml-auto font-mono text-[11px] opacity-75">{cat === 'Fields' ? 'Fields & Curves' : cat}</span>
      </div>
      {/* Ports: they swell toward the pointer when the card is hovered. */}
      <span aria-hidden="true" className="tool-port absolute top-5 -left-[5px]" style={{ background: c.hue }} />
      <span aria-hidden="true" className="tool-port absolute top-5 -right-[5px]" style={{ background: c.hue }} />
      <div className="art-canvas mt-3 aspect-[16/10] rounded-[12px]">{art}</div>
      <div className="flex flex-1 flex-col p-5">
        <h3 className="text-[19px] font-semibold tracking-tight">{title}</h3>
        <p className="mt-2 flex-1 text-[15px] leading-relaxed text-gl-ink-2">{text}</p>
        <Link
          href={href}
          className="mt-4 inline-flex items-center gap-1 self-start rounded-md text-[15px] font-medium text-gl-blue-soft after:absolute after:inset-0 after:rounded-[16px] hover:underline hover:underline-offset-4 focus-visible:outline-2 focus-visible:outline-offset-4 focus-visible:outline-gl-blue"
        >
          Learn more<span className="sr-only"> about {node.toLowerCase()}</span>
          <svg aria-hidden="true" viewBox="0 0 16 16" className="size-3.5 transition-transform duration-500 ease-spring group-hover:translate-x-1" fill="none">
            <path d="M6 3.5 10.5 8 6 12.5" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" />
          </svg>
        </Link>
      </div>
    </article>
  );
}
