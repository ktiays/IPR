# Browser demo

A web page that renders an animated layer tree with IPR's [WebGPU or WebGL 2](../../Documentation/Backends.md)
backend into a canvas (`main.cpp` and `shell.html`).
Each backend compiles into its own `.js` and `.wasm` artifact (`IPRWebGPUDemo` and `IPRWebGLDemo`) so
WebGL 2 clients do not download WebGPU bindings. At startup `IPRWebDemo.html` probes `navigator.gpu` and
`requestAdapter()`, loading `IPRWebGPUDemo.js` when WebGPU is available and `IPRWebGLDemo.js` otherwise
(`?backend=webgl` or `?backend=webgpu` forces a specific backend).

The host:
- requests a WebGPU adapter/device or creates a WebGL 2 context;
- configures `SurfaceOutput` at the canvas's backing size, following its CSS size and `devicePixelRatio`;
- renders in a `requestAnimationFrame` loop.

The page is a gallery of animated tiles, one per capability the backend executes today. The host
reports each tile's rectangle, and the page draws its caption over the canvas:
- corner curves: circular, continuous and per-corner radii;
- shadows: a bounds shadow and the image shadow of a path;
- shape paths, filled and stroked, with round caps and joins;
- an image clipped by a rounded container, through corner masks;
- group opacity with a hue-rotating colour matrix;
- a rotation through a perspective projection;
- a Gaussian blur with an animated radius;
- a backdrop layer that blurs and lightens what is behind it;
- a variable blur whose radius follows a mask layer;
- a signed distance field: a smooth union and a subtraction, through its visualization effect;
- Liquid Glass: a glass background filter on a backdrop layer, shaped by a distance field;
- the pointwise filters: brightness, colour add, multiply colour, a saturation matrix, alpha threshold.

The page logs any feature the scene uses that the backend does not support yet to the console.

## Build and run

From the repository root. Every tool except CMake, Ninja and git is fetched into `External/`:

```sh
python3 Scripts/fetch-dawn.py             # only needed when building WebGPU
python3 Scripts/fetch-emsdk.py
python3 Scripts/build-browser.py          # builds both WebGPU and WebGL 2 (--backend webgl for WebGL 2 only)
python3 -m http.server 8765 --bind 127.0.0.1 --directory build-web/Example/Web
```

Open <http://127.0.0.1:8765/IPRWebDemo.html> (or append `?backend=webgl` to force WebGL 2). The line
under the canvas names the active backend and GPU adapter/renderer. Diagnostics go to the console.
