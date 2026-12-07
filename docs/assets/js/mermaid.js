// Render ```mermaid code blocks as diagrams (kramdown outputs them as <pre><code class="language-mermaid">).
import mermaid from 'https://cdn.jsdelivr.net/npm/mermaid@11/dist/mermaid.esm.min.mjs';

const blocks = document.querySelectorAll('pre > code.language-mermaid');
blocks.forEach((code) => {
  const div = document.createElement('div');
  div.className = 'mermaid';
  div.textContent = code.textContent;
  code.parentElement.replaceWith(div);
});

if (blocks.length) {
  mermaid.initialize({ startOnLoad: false, theme: 'neutral', securityLevel: 'strict' });
  await mermaid.run({ querySelector: '.mermaid' });
}
