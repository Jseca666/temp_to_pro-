# Architecture Diagram Style Guide

This workspace's default architecture diagram format is a zoomable diagram
booklet. Use this format when the user asks for project architecture, module
layers, data flow, realtime pipeline, or research-style diagrams.

## Default Output

Create a directory under `figures/`, for example:

```text
figures/<topic>-map/
```

The directory should contain:

- `index.html`: booklet entry page with navigation and embedded previews.
- Numbered Mermaid sources: `01-*.mmd`, `02-*.mmd`, ...
- Matching Markdown wrappers: `01-*.md`, `02-*.md`, ...
- Matching zoomable SVG renders: `01-*.svg`, `02-*.svg`, ...
- Matching PNG previews: `01-*.png`, `02-*.png`, ...

Prefer SVG for inspection because it can be zoomed without losing detail. PNG is
for quick preview in chat or file browsers.

## Language And Naming

- Visible labels should use Chinese module names by default.
- Keep common technical abbreviations when they are clearer: `AI`, `PID`, `I/O`,
  `GPU`, `ADB`, `YOLO`, `socket`, `NMS`.
- Do not expose source file names in the first-pass architecture layer unless
  the user asks for code mapping. Start from logical modules and relationships.
- Use stable module nouns instead of temporary bug symptoms.

## Diagram Structure

For complex realtime/control systems, make a booklet instead of one oversized
diagram:

1. `01-overview`: overall layered module map.
2. One diagram per high-signal chain, such as video frames, AI perception,
   manual input, control arbitration, touch execution, observability, or
   runtime assets.
3. Cross-cutting concerns should be shown as their own plane rather than mixed
   into every hot path.

Recommended visual structure:

- Use Mermaid `flowchart` with `subgraph` blocks for layers or planes.
- Prefer left-to-right dataflow for pipelines and top-to-bottom for layered
  architecture.
- Keep node labels short enough to read when zoomed.
- Use Chinese layer names such as `外部真实世界`, `I/O 边界平面`,
  `实时数据平面`, `应用编排平面`, and `观测验证平面` when they fit the
  project.
- Keep hot-path arrows visually separate from feedback, diagnostics, and config
  arrows.

## Rendering

Render Mermaid sources to both SVG and PNG. Use the workspace Puppeteer config
when available:

```powershell
npx -y @mermaid-js/mermaid-cli `
  -i .\figures\<topic>-map\01-overview.mmd `
  -o .\figures\<topic>-map\01-overview.svg `
  --puppeteerConfigFile .\figures\puppeteer-config.json `
  --backgroundColor white

npx -y @mermaid-js/mermaid-cli `
  -i .\figures\<topic>-map\01-overview.mmd `
  -o .\figures\<topic>-map\01-overview.png `
  --puppeteerConfigFile .\figures\puppeteer-config.json `
  --backgroundColor white
```

Before handoff, verify that:

- `index.html` opens and links to SVG/source files.
- SVG and PNG files were regenerated after Mermaid edits.
- Chinese labels render correctly in the generated images.
- `rg -n "[ \t]+$" figures/<topic>-map` finds no trailing whitespace.

## Current Reference

The current reference implementation is:

```text
figures/architecture-logical-map/index.html
```

Use it as the template for future architecture diagram booklets.
