// Native menu art. Reconstruct a directional footprint from the installed
// atlas. Capped lobes preserve the little dark strokes in the filigree.
sampler2D atlas : register(s0);
float4 size : register(c0);
float4 mode : register(c1);
float energy(float4 c) { return dot(c.rgb, float3(.26,.56,.18))*c.a + .32*c.a; }
float4 sampleAt(float2 p) { return tex2D(atlas, (p+.5)*size.zw); }
float4 MenuPS(float4 color : COLOR0, float2 uv : TEXCOORD0) : COLOR0 {
    float2 p=uv*size.xy-.5, cell=floor(p), f=p-cell;
    float4 a=sampleAt(cell), b=sampleAt(cell+float2(1,0));
    float4 c=sampleAt(cell+float2(0,1)), d=sampleAt(cell+1);
    float4 lo=min(min(a,b),min(c,d)), hi=max(max(a,b),max(c,d));
    float4 y=float4(energy(a),energy(b),energy(c),energy(d));
    float2 grad=float2(y.y+y.w-y.x-y.z,y.z+y.w-y.x-y.y);
    float edge=saturate(dot(grad,grad)*3);
    float2 n=grad*rsqrt(.0001+dot(grad,grad));
    float4 sum=0;
    float total=0;
    [unroll] for(int j=-1;j<=2;++j) {
        [unroll] for(int i=-1;i<=2;++i) {
            if ((i==-1 || i==2) && (j==-1 || j==2)) continue;
            float2 t=float2(i,j), delta=t-f;
            float across=dot(n,delta);
            float r=min(4, dot(delta,delta)*(1-.12*edge)+.23*edge*across*across);
            float w=(1-r)*(1-.25*r)*(1-.25*r)*(1-.25*r);
            w=max(w,.48*w);
            float4 s=sampleAt(cell+t);
            // Avoid drawing colours from the fully transparent texels outside an ornament.
            s.rgb*=s.a;
            sum+=w*s;
            total+=w;
        }
    }
    float4 result=sum/max(.08,total);
    result.rgb/=max(.035,result.a);
    result=clamp(result,lo,hi);
    return lerp(result*color,result,mode.z);
}
