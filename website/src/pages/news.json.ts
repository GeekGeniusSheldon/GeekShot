// The News posts as JSON, newest first, for Longshot Launcher's News panel: each post's title, day, summary and page.
// Made at build time, beside the pages.
import type { APIRoute } from 'astro';
import { getCollection } from 'astro:content';
import { siteUrl } from '../site.ts';

export const prerender = true;

export const GET: APIRoute = async () => {
  const posts = (await getCollection('docs', ({ id, data }) => id.startsWith('news/') && data.date))
    .sort((a, b) => b.data.date!.getTime() - a.data.date!.getTime())
    .map(({ id, data }) => ({
      title: data.title,
      date: data.date!.toISOString().slice(0, 10),
      description: data.description ?? '',
      url: `${siteUrl}/${id}/`,
    }));
  return new Response(JSON.stringify({ posts }, null, 2) + '\n', {
    headers: { 'Content-Type': 'application/json; charset=utf-8' },
  });
};
