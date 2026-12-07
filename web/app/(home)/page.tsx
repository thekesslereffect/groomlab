// SPDX-License-Identifier: Apache-2.0
import { EveryApp } from '@/components/home/every-app';
import { Hero } from '@/components/home/hero';
import { OutputCta } from '@/components/home/output-cta';
import { PageRail } from '@/components/home/page-rail';
import { PlaySection } from '@/components/home/play-section';
import { Toolkit } from '@/components/home/toolkit';

// The hero: a head of curls in 3D beside the promise. Then how a groom is made, in words, and
// below it the page is one graph, every section a node on the page wire: one groom in every app
// and the toolkit. Then getting it (with the benchmark and the source in one line).
export default function HomePage() {
  return (
    <>
      <Hero />
      <PlaySection />
      <div className="relative">
        <PageRail />
        <EveryApp />
        <Toolkit />
      </div>
      <OutputCta />
    </>
  );
}
