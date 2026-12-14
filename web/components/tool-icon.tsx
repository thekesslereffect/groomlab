// SPDX-License-Identifier: Apache-2.0
import type { CSSProperties } from 'react';
import { category } from '@/components/home/graph-theme';
import { toolIcons, type ToolIconName } from '@/components/icons/tool-icons.generated';
import { cn } from '@/lib/cn';
import { nodeCategory } from '@/lib/nodes';

/*
 * GroomLab's own icons, from the files every host draws (hosts/app/icons, components/icons):
 * the app's line icons, the Graph Editor's node glyphs and the brushes' two-tone icons in their
 * group's color, as in Groom Tools.
 */

type IconProps = { className?: string; style?: CSSProperties; title?: string };

function Svg({ markup, className, style, title }: IconProps & { markup: string }) {
  return (
    <span
      role={title ? 'img' : undefined}
      aria-label={title}
      aria-hidden={title ? undefined : true}
      className={cn('inline-block shrink-0 [&>svg]:block [&>svg]:size-full', className)}
      style={style}
      dangerouslySetInnerHTML={{ __html: markup }}
    />
  );
}

/** One of the app's line icons (ui_*.svg): eye, graph, play, export... in currentColor. */
export function ToolIcon({ name, ...props }: IconProps & { name: string }) {
  const markup = toolIcons[name as ToolIconName];
  if (!markup) return null;
  return <Svg markup={markup} {...props} className={cn('size-5', props.className)} />;
}

/** The Graph Editor's glyph for a node type (the quick node buttons'), in its category's color. */
export function NodeGlyph({ type, tinted = true, ...props }: IconProps & { type: string; tinted?: boolean }) {
  const markup = toolIcons[`node:${type}` as ToolIconName];
  if (!markup) return null;
  const color = tinted ? category[nodeCategory(type)].ink : undefined;
  return <Svg markup={markup} {...props} className={cn('size-5', props.className)} style={{ color, ...props.style }} />;
}

export function hasNodeGlyph(type: string) {
  return `node:${type}` in toolIcons;
}

/* The brush groups of Groom Tools and their colors (Playful's icons: create, shape, trim, paint). */
export const brushGroups = {
  create: { label: 'Create', color: '#2ECC8F', brushes: ['place', 'draw', 'roots', 'clone', 'part', 'flow'] },
  shape: { label: 'Shape', color: '#2F7BF6', brushes: ['comb', 'slide', 'smooth', 'lift', 'twist', 'attract', 'shape'] },
  trim: { label: 'Trim', color: '#FF4D4F', brushes: ['cut', 'length', 'lengths', 'erase'] },
  guides: { label: 'Guides', color: '#FFC53D', brushes: ['paint', 'select', 'freeze', 'invert', 'unfreeze'] },
} as const;
export type BrushGroup = keyof typeof brushGroups;

const FREEZE = '#83AFCE';
const brushNames: Record<string, string> = { shape: 'Tube', lengths: 'Lengths', place: 'Place', roots: 'Roots' };
export const brushTitle = (b: string) => brushNames[b] ?? b[0].toUpperCase() + b.slice(1);

function groupOf(brush: string): BrushGroup {
  for (const [g, v] of Object.entries(brushGroups)) if ((v.brushes as readonly string[]).includes(brush)) return g as BrushGroup;
  return 'shape';
}

/* The hosts' shade and tint of a group color (widgets.py _mix: 38% to black, 50% to white). */
function mix(hex: string, to: string, t: number) {
  const a = parseInt(hex.slice(1), 16);
  const b = parseInt(to.slice(1), 16);
  const ch = (s: number) => Math.round(((a >> s) & 255) * (1 - t) + ((b >> s) & 255) * t);
  return `#${((ch(16) << 16) | (ch(8) << 8) | ch(0)).toString(16).padStart(6, '0')}`;
}

/** A brush's icon in its group's two tones (the hair in currentColor), as on the Groom Tools tiles. */
export function BrushIcon({ name, ...props }: IconProps & { name: string }) {
  const markup = toolIcons[`brush:${name}` as ToolIconName];
  if (!markup) return null;
  const main = ['freeze', 'invert', 'unfreeze'].includes(name) ? FREEZE : brushGroups[groupOf(name)].color;
  const vars = { '--g': main, '--g-shade': mix(main, '#000000', 0.38), '--g-tint': mix(main, '#ffffff', 0.5) } as CSSProperties;
  return <Svg markup={markup} {...props} className={cn('size-7', props.className)} style={{ ...vars, ...props.style }} />;
}

/**
 * A docs page's icon from its frontmatter (`icon:`): "brush:comb" a brush, "node:Clump" a node
 * glyph, else one of the app's line icons ("graph", "camera"...).
 */
export function DocIcon({ name }: { name: string }) {
  if (name.startsWith('brush:')) return <BrushIcon name={name.slice(6)} className="size-[18px] text-fd-foreground" />;
  if (name.startsWith('node:')) return <NodeGlyph type={name.slice(5)} className="size-4" />;
  return <ToolIcon name={name} className="size-4" />;
}
