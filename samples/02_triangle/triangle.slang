// No vertex buffer: the vertex shader picks each corner by its index.
// Clip space is y-up on every backend.

struct VertexOut {
    float4 position : SV_Position;
    float3 color    : COLOR0;
};

[shader("vertex")]
VertexOut vertex_main(uint vertex_id : SV_VertexID) {
    const float2 positions[3] = { float2(0.0, 0.6), float2(-0.6, -0.6), float2(0.6, -0.6) };
    const float3 colors[3]    = { float3(1.0, 0.0, 0.0), float3(0.0, 1.0, 0.0), float3(0.0, 0.0, 1.0) };

    VertexOut o;
    o.position = float4(positions[vertex_id], 0.0, 1.0);
    o.color = colors[vertex_id];
    return o;
}

[shader("fragment")]
float4 fragment_main(VertexOut i) : SV_Target {
    return float4(i.color, 1.0);
}
