// SPDX-License-Identifier: Apache-2.0
import { llms, loader, type LoaderPlugin } from 'fumadocs-core/source';
import { createElement } from 'react';
import { brushTitle, DocIcon } from '@/components/tool-icon';
import { docsContentRoute, docsImageRoute, docsRoute } from './shared';
import { defineDocs } from 'fumadocs-mdx/macro';
import { metaSchema, pageSchema } from 'fumadocs-core/source/schema';

const docs = defineDocs({
  dir: 'content/docs',
  docs: {
    schema: pageSchema,
    postprocess: {
      includeProcessedMarkdown: true,
    },
  },
  meta: {
    schema: metaSchema,
  },
});

/** The sidebar's page icons: GroomLab's own (components/tool-icon DocIcon), named in each page's frontmatter. */
function toolIconsPlugin(): LoaderPlugin {
  const replace = <T extends { icon?: unknown }>(node: T) => {
    if (typeof node.icon === 'string') node.icon = createElement(DocIcon, { name: node.icon });
    return node;
  };
  return { name: 'groomlab:tool-icons', transformPageTree: { file: replace, folder: replace, separator: replace } };
}

// See https://fumadocs.dev/docs/headless/source-api for more info
export const source = loader({
  baseUrl: docsRoute,
  source: docs.toFumadocsSource(),
  plugins: [toolIconsPlugin()],
});

/** The docs' node and brush chips (components/doc-chips) as the plain names they stood for, for the Markdown copies. */
function plainChips(text: string) {
  return text
    .replace(/<Node type="(\w+)">([^<]*)<\/Node>/g, '**$2**')
    .replace(/<Node type="(\w+)" \/>/g, '**$1**')
    .replace(/<Brush name="(\w+)">([^<]*)<\/Brush>/g, '**$2**')
    .replace(/<Brush name="(\w+)" \/>/g, (_, name: string) => `**${brushTitle(name)}**`);
}

export const docsLlms = llms(source, {
  renderPage: async (page) => `# ${page.data.title} (${page.url})

${plainChips(await page.data.getText('processed'))}`,
});
