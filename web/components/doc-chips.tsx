// SPDX-License-Identifier: Apache-2.0
import type { CSSProperties } from 'react';
import { category } from '@/components/home/graph-theme';
import { BrushIcon, brushTitle, hasNodeGlyph, NodeGlyph } from '@/components/tool-icon';
import { nodeCategory } from '@/lib/nodes';

/*
 * Nodes and brushes named in the docs' text, drawn as the tool draws them: a node with its Graph
 * Editor glyph (or its category's dot) on a faint fill of its category color, a brush with its
 * two-tone Groom Tools icon. `<Node type="Clump" />`, `<Brush name="comb" />`.
 */

const chip =
  'not-prose mx-px inline-flex items-center gap-1 rounded-[6px] border px-1.5 align-middle text-[0.875em] leading-[1.45] font-semibold whitespace-nowrap';

export function Node({ type, children }: { type: string; children?: string }) {
  const c = category[nodeCategory(type)];
  return (
    <span
      className={`${chip} border-[color-mix(in_srgb,var(--hue)_45%,transparent)] bg-[color-mix(in_srgb,var(--hue)_14%,transparent)] text-fd-foreground dark:text-[var(--ink)]`}
      style={{ '--hue': c.hue, '--ink': c.ink } as CSSProperties}
    >
      {hasNodeGlyph(type) ? (
        <NodeGlyph type={type} tinted={false} className="size-[1.05em] text-[var(--hue)] dark:text-[var(--ink)]" />
      ) : (
        <span aria-hidden="true" className="size-[0.5em] rounded-full bg-[var(--hue)]" />
      )}
      {children ?? type}
    </span>
  );
}

export function Brush({ name, children }: { name: string; children?: string }) {
  return (
    <span className={`${chip} border-fd-border bg-fd-muted text-fd-foreground`}>
      <BrushIcon name={name} className="-my-[0.15em] size-[1.3em]" />
      {children ?? brushTitle(name)}
    </span>
  );
}
