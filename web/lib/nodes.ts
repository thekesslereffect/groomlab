// SPDX-License-Identifier: Apache-2.0
import type { Category } from '@/components/home/graph-theme';

/*
 * Every built-in node by Graph Editor category, in Add Node's order (engine/core/src/node_catalog.cpp,
 * engine/core/include/groomlab/builtin_operators.inc; the table in content/docs/node-graph.mdx).
 * The landing page's node palette and the docs' node chips read it.
 */
export const nodeCategories: { name: string; cat: Category; nodes: string[] }[] = [
  { name: 'Sources', cat: 'Sources', nodes: ['Scalp', 'Guides', 'ColliderMesh', 'ImportCurves', 'Reference'] },
  { name: 'Grow', cat: 'Grow', nodes: ['Scatter', 'Interpolate', 'GuideLength', 'Cull'] },
  {
    name: 'Shape',
    cat: 'Shape',
    nodes: ['Length', 'Width', 'Resample', 'Direction', 'Flow', 'Part', 'Smooth', 'Mirror', 'RestoreLength', 'SculptGuides', 'SculptStrands', 'Lay'],
  },
  { name: 'Deform', cat: 'Deform', nodes: ['Bend', 'Transform', 'BlendNeighbors', 'Gravity', 'Displace', 'FollowGuides'] },
  { name: 'Collide', cat: 'Collide', nodes: ['Collide', 'SelfCollide', 'PressLocks', 'MeshCut'] },
  {
    name: 'Look',
    cat: 'Look',
    nodes: ['Clump', 'Repel', 'Twist', 'Braid', 'Bun', 'Noise', 'Curl', 'Flyaway', 'Static', 'Tangle', 'Wet', 'Instance', 'Scales', 'Spectrum', 'Roll'],
  },
  { name: 'Motion', cat: 'Motion', nodes: ['Wind', 'Jiggle', 'Simulate', 'GuideCache', 'DriveGuides', 'SkinResponse'] },
  { name: 'Feathers', cat: 'Feathers', nodes: ['Propagate', 'Plume'] },
  { name: 'Color', cat: 'Color', nodes: ['HairColor', 'Bands', 'FeatherColor', 'RenderData'] },
  { name: 'Convert', cat: 'Convert', nodes: ['ToGuides', 'ToStrands', 'ToMesh'] },
  {
    name: 'Fields & Curves',
    cat: 'Fields',
    nodes: ['Map', 'Expression', 'Script', 'Control', 'FieldNoise', 'FieldRemap', 'FieldCombine', 'Layers', 'ColorLayers', 'Curve', 'MeshDistance'],
  },
  {
    name: 'Utility',
    cat: 'Utility',
    nodes: ['Value', 'Group', 'Blend', 'Attribute', 'Split', 'Merge', 'Switch', 'Compound', 'SmoothChannel', 'Debug', 'Output'],
  },
  { name: 'Games', cat: 'Games', nodes: ['Cards'] },
];

const byNode = new Map(nodeCategories.flatMap((c) => c.nodes.map((n) => [n, c.cat] as const)));

/** A node type's category (Utility when the type is not a built-in). */
export function nodeCategory(type: string): Category {
  return byNode.get(type) ?? 'Utility';
}

/** The Graph Editor bar's quick node buttons, in their order (node_catalog.cpp quickNodeTypes). */
export const quickNodes = ['Scatter', 'Interpolate', 'Clump', 'Noise', 'Curl', 'Length', 'Width', 'HairColor', 'Map', 'Expression'] as const;

/** The names the Graph Editor shows for a type (its title: "HairColor" reads "Hair Color"). */
export function nodeTitle(type: string): string {
  return type.replace(/([a-z])([A-Z])/g, '$1 $2');
}
