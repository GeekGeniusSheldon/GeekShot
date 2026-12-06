import { defineCollection } from 'astro:content';
import { z } from 'astro/zod';
import { docsSchema, i18nSchema } from '@astrojs/starlight/schema';
import { i18nLoader } from '@astrojs/starlight/loaders';
import { longshotDocsLoader } from './repo-docs/loader.ts';

export const collections = {
  docs: defineCollection({ loader: longshotDocsLoader(), schema: docsSchema({
    // A news post's day, which the News page sorts and shows by.
    extend: z.object({ date: z.coerce.date().optional() }),
  }) }),
  // Starlight's interface wording, where ours differs from its default.
  i18n: defineCollection({ loader: i18nLoader(), schema: i18nSchema() }),
};
