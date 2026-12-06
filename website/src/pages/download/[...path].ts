// The launcher's download links under `astro dev` (src/lib/download-route.ts; the Worker answers them itself).
import type { APIRoute } from 'astro';
import { answerDownload } from '../../lib/download-route.ts';
export const prerender = false;

export const GET: APIRoute = ({ params, locals }) => answerDownload(params.path ?? '', locals.cfContext ?? { waitUntil() {} });
