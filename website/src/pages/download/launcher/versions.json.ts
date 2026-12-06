// /download/launcher/versions.json under `astro dev` (src/lib/download-route.ts; the Worker answers it itself).
import type { APIRoute } from 'astro';
import { answerVersions } from '../../../lib/download-route.ts';
export const prerender = false;

export const GET: APIRoute = ({ locals }) => answerVersions(locals.cfContext ?? { waitUntil() {} });
