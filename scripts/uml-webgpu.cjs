// Independent Dawn validation in the Debian guest. No browser flags or canvas.
'use strict';
const {create, globals} = require('./dawn.node');
Object.assign(globalThis, globals);
const gpu = create(['backend=vulkan']);
const expected = process.env.UML_VK_DRIVER;
const timeout = setTimeout(() => { console.error('WebGPU timed out'); process.exit(1); }, 60000);
async function verify(device) {
    const n = 1024, width = 64, pitch = width * 4;
    const source = device.createBuffer({size: n * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC});
    const read = device.createBuffer({size: n * 4 + pitch * width, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
    const target = device.createTexture({size: [width, width], format: 'rgba8unorm',
        usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC});
    const module = device.createShaderModule({code: `
        @group(0) @binding(0) var<storage, read_write> values: array<u32>;
        @compute @workgroup_size(64) fn compute(@builtin(global_invocation_id) id: vec3u) {
            values[id.x] = id.x * 7u + 4u;
        }
        @vertex fn vertex(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
            let pos = array(vec2f(-0.8, -0.8), vec2f(0.8, -0.8), vec2f(0.0, 0.8));
            return vec4f(pos[i], 0, 1);
        }
        @fragment fn fragment() -> @location(0) vec4f { return vec4f(0, 1, 0, 1); }
    `});
    const compute = device.createComputePipeline({layout: 'auto', compute: {module, entryPoint: 'compute'}});
    const render = device.createRenderPipeline({layout: 'auto', vertex: {module, entryPoint: 'vertex'},
        fragment: {module, entryPoint: 'fragment', targets: [{format: target.format}]}});
    const encoder = device.createCommandEncoder();
    const pass = encoder.beginComputePass();
    pass.setPipeline(compute);
    pass.setBindGroup(0, device.createBindGroup({layout: compute.getBindGroupLayout(0),
        entries: [{binding: 0, resource: {buffer: source}}]}));
    pass.dispatchWorkgroups(n / 64);
    pass.end();
    const draw = encoder.beginRenderPass({colorAttachments: [{view: target.createView(),
        loadOp: 'clear', clearValue: [1, 0, 0, 1], storeOp: 'store'}]});
    draw.setPipeline(render);
    draw.draw(3);
    draw.end();
    encoder.copyBufferToBuffer(source, 0, read, 0, n * 4);
    encoder.copyTextureToBuffer({texture: target}, {buffer: read, offset: n * 4, bytesPerRow: pitch}, [width, width]);
    device.queue.submit([encoder.finish()]);
    await read.mapAsync(GPUMapMode.READ);
    const result = new Uint32Array(read.getMappedRange());
    for (let i = 0; i < n; i++) if (result[i] !== i * 7 + 4) throw Error(`compute mismatch at ${i}`);
    let checked = 0;
    // Skip only samples near triangle edges, where subpixel rounding can differ.
    for (let y = 0; y < width; ++y) for (let x = 0; x < width; ++x) {
        const u = Math.abs((2 * x + 1) / width - 1), v = 1 - (2 * y + 1) / width;
        const edge = Math.min(v + 0.8, 0.8 - v - 2 * u);
        if (Math.abs(edge) < 0.04) continue;
        if (result[n + y * width + x] !== (edge > 0 ? 0xff00ff00 : 0xff0000ff)) throw Error(`pixel mismatch at ${x},${y}`);
        checked++;
    }
    read.unmap();
    return `WGSL compute=${n} triangle=${checked} pixels verified`;
}
async function run() {
    const adapter = await gpu.requestAdapter();
    if (!adapter || adapter.info.isFallbackAdapter !== false) throw Error('hardware Vulkan adapter required');
    const {vendor, device: model, description} = adapter.info;
    console.log(vendor, model, description);
    if (!/adreno/i.test(model) || !['vulkan','turnip'].includes(expected) || /turnip/i.test(model) !== (expected === 'turnip')) {
        throw Error('unexpected Vulkan driver');
    }
    const device = await adapter.requestDevice();
    try {
        const failure = new Promise((_, reject) => {
            device.lost.then(info => reject(Error(`device lost ${info.message}`)));
            device.addEventListener('uncapturederror', e => reject(e.error));
        });
        device.pushErrorScope('validation');
        const result = await Promise.race([verify(device), failure]);
        const error = await Promise.race([device.popErrorScope(), failure]);
        if (error) throw error;
        console.log(result);
    } finally { device.destroy(); }
}
run().then(() => clearTimeout(timeout)).catch(e => { console.error(e); process.exit(1); });
