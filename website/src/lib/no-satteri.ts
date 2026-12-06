// Stands in for Satteri's WebAssembly build (@bruits/satteri-wasm32-wasi) in the server build (astro.config.ts). Astro's
// server output for the download routes takes in Starlight's middleware, and through it Astro's Markdown support, which
// reaches Satteri; none of it runs in the Worker (src/worker.ts answers those paths itself, and every Markdown page is
// built ahead of time), but the build must resolve it. Each of its functions throws if it is ever called.
const none = (name: string) => () => { throw new Error(`The Worker renders no Markdown (${name})`); };
export const applyCommandsAndCompileHandle = none('applyCommandsAndCompileHandle');
export const applyCommandsAndConvertToHastHandle = none('applyCommandsAndConvertToHastHandle');
export const applyCommandsAndRenderHandle = none('applyCommandsAndRenderHandle');
export const applyCommandsToHandle = none('applyCommandsToHandle');
export const applyCommandsToMdastHandle = none('applyCommandsToMdastHandle');
export const applyMdastCommandsAndConvertAndCompile = none('applyMdastCommandsAndConvertAndCompile');
export const applyMdastCommandsAndConvertAndRender = none('applyMdastCommandsAndConvertAndRender');
export const compileHandle = none('compileHandle');
export const compileMdx = none('compileMdx');
export const convertMdastToHastHandle = none('convertMdastToHastHandle');
export const createHastHandle = none('createHastHandle');
export const createHastHandleFromHtml = none('createHastHandleFromHtml');
export const createHastHandleWithFrontmatter = none('createHastHandleWithFrontmatter');
export const createMdastHandle = none('createMdastHandle');
export const createMdxHastHandle = none('createMdxHastHandle');
export const createMdxHastHandleWithFrontmatter = none('createMdxHastHandleWithFrontmatter');
export const createMdxMdastHandle = none('createMdxMdastHandle');
export const dropHandle = none('dropHandle');
export const getHandleSource = none('getHandleSource');
export const getMdastFrontmatter = none('getMdastFrontmatter');
export const getNodeData = none('getNodeData');
export const markdownToHtmlFast = none('markdownToHtmlFast');
export const markdownToJsFast = none('markdownToJsFast');
export const mdastTextContentHandle = none('mdastTextContentHandle');
export const mdxToJsFast = none('mdxToJsFast');
export const parseEsm = none('parseEsm');
export const parseExpression = none('parseExpression');
export const parseToHtml = none('parseToHtml');
export const renderHandle = none('renderHandle');
export const serializeHandle = none('serializeHandle');
export const setNodeData = none('setNodeData');
export const textContentHandle = none('textContentHandle');
export const walkHandle = none('walkHandle');
export const walkMdastHandle = none('walkMdastHandle');
