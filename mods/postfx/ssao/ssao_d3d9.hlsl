// Screen-space ambient occlusion for DS2Graphics (post.cpp), Direct3D 9 shader model 3.0. Our own code.
// Depth comes from an INTZ depth texture that replaces the game's depth buffer (post.cpp); DS2 renders the world
// with a fixed-function perspective projection, whose terms are passed in c1, so view-space positions can be
// rebuilt from depth: z = P43 / (d - P33), x = (2u - 1) z / P11, y = (1 - 2v) z / P22.
// Passes: AoPS (occlusion, full resolution) -> BlurPS twice (depth-aware, horizontal then vertical) ->
// ApplyPS (multiplied into the back buffer by the blend state). DebugPS shows linear depth / AO for checking.
// Compiled offline by ssao/build_shaders.py (fxc) into ssao_shaders.h.
float4 rtMetrics : register(c0);   // 1/w, 1/h, w, h
float4 proj : register(c1);        // P11, P22, P33, P43
float4 params : register(c2);      // radius (m), intensity, bias (sine of the angle above the surface), fade distance (m)
float4 blurDir : register(c3);     // xy = one texel step of the blur, z = depth difference it stops at (part of the distance)
float4 debug : register(c4);       // x: 0 = AO, 1 = depth
float4 fogFade : register(c5);     // x = view distance where the AO starts to fade out, y = where it is gone (the fog's end / the far plane)

// In lit mode the last pass reuses s0 for the resolved scene.
float4 axisX : register(c6);
float4 axisY : register(c7);
float4 axisZ : register(c8);
sampler2D depthTex : register(s0);   // INTZ: r = depth 0..1
sampler2D aoTex : register(s1);
float2 depthOffset : register(c20);  // SSAA: centre of the top left sample of each 2x2 block

float DepthAt(float2 uv) {
    return tex2Dlod(depthTex, float4(uv + depthOffset, 0, 0)).r;
}

void FullscreenVS(inout float4 position : POSITION, inout float2 texcoord : TEXCOORD0) {
    position.xy += float2(-rtMetrics.x, rtMetrics.y);   // D3D9 half-pixel offset
}

// Screen rectangles that test the world's stencil must use the enlarged target too.
// c0 holds the scale and bias from logical pixels to clip space.
void ScreenVS(inout float4 position : POSITION, inout float4 color : COLOR0, inout float2 uv : TEXCOORD0) {
    position.xy = position.xy * rtMetrics.xy + rtMetrics.zw;
    position = float4(position.xyz, 1) / position.w;
}

float ViewZ(float d) { return proj.w / (d - proj.z); }

float3 ViewPos(float2 uv) {
    float z = ViewZ(DepthAt(uv));
    return float3((uv.x * 2 - 1) * z / proj.x, (1 - uv.y * 2) * z / proj.y, z);
}

// 12 directions on a spiral, scaled by the radius projected to the screen.
static const float2 kDirs[12] = {
    float2(1.000, 0.000), float2(0.866, 0.500), float2(0.500, 0.866), float2(0.000, 1.000),
    float2(-0.500, 0.866), float2(-0.866, 0.500), float2(-1.000, 0.000), float2(-0.866, -0.500),
    float2(-0.500, -0.866), float2(0.000, -1.000), float2(0.500, -0.866), float2(0.866, -0.500)};

// The rotation of the sample pattern: 16 angles in a 4x4 tile, which the 9-tap blur averages away. Random angles leave grain that sticks to the screen
// while the camera moves. The pattern repeats every 90 degrees, so the angles cover just that.
static const float kTile[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

// The view distance of one pixel out of each step x step block, for the samples around a pixel: they lie dozens of pixels apart, and in the full depth
// buffer every one of them is a cache miss.
sampler2D farTex : register(s2);
float4 farGrid : register(c19);   // step, 1/step, 1/width and 1/height of the small map

float4 FarPS(float2 uv : TEXCOORD0) : COLOR {
    float2 texel = floor(uv / farGrid.zw) * farGrid.x + floor(farGrid.x * 0.5);
    float d = DepthAt((texel + 0.5) * rtMetrics.xy);
    return d < 0.99999 ? ViewZ(d) : 1e6;
}

float4 AoPS(float2 uv : TEXCOORD0) : COLOR {
    float d = DepthAt(uv);
    if (d >= 0.99999) return float4(1, 1, 0, 0);                 // nothing drawn (far plane)
    float3 p = ViewPos(uv);
    // Face normal (towards the camera) from the neighbour that is nearer in depth on each axis. ddx/ddy take one step for a block of 2x2 pixels,
    // also across a silhouette: dashed dark lines along thin things. At the screen's border only the inner neighbour exists.
    float3 nx = ViewPos(uv + float2(rtMetrics.x, 0)) - p;
    float3 px = p - ViewPos(uv - float2(rtMetrics.x, 0));
    float3 ny = ViewPos(uv + float2(0, rtMetrics.y)) - p;
    float3 py = p - ViewPos(uv - float2(0, rtMetrics.y));
    float4 inside = float4(uv + rtMetrics.xy < 1, uv - rtMetrics.xy > 0);
    float3 a = abs(nx.z) + (1 - inside.x) * 1e6 < abs(px.z) + (1 - inside.z) * 1e6 ? nx : px;
    float3 b = abs(ny.z) + (1 - inside.y) * 1e6 < abs(py.z) + (1 - inside.w) * 1e6 ? ny : py;
    float3 n = cross(a, b);
    n *= rsqrt(max(dot(n, n), 1e-22));
    float2 screenRadius = params.x * proj.xy / p.z * 0.5;        // radius in uv units at this depth
    float occlusion = 0;
    float2 cell = floor(frac(uv * rtMetrics.zw / 4) * 4);
    float tile = kTile[cell.y * 4 + cell.x];
    float jitter = (tile + 0.5) / 16 * 1.5707963;
    float2x2 rot = float2x2(cos(jitter), -sin(jitter), sin(jitter), cos(jitter));
    for (int i = 0; i < 12; ++i) {
        // Three rings, each a third of the radius wide: where in its ring a sample lies differs from pixel to pixel of the tile and among the four of a
        // ring. On three fixed circles everything small and upright stood in three visible circles of shadow.
        float scale = (i % 3 + 0.5 + frac(tile * 0.4375 + i / 3 * 0.25 + 0.03125)) / 3.0;
        float2 suv = uv + mul(rot, kDirs[i]) * screenRadius * scale * float2(1, -1);
        float2 cellAt = floor(suv * rtMetrics.zw * farGrid.y);
        float sz = tex2Dlod(farTex, float4((cellAt + 0.5) * farGrid.zw, 0, 0)).r;
        suv = (cellAt * farGrid.x + floor(farGrid.x * 0.5) + 0.5) * rtMetrics.xy;   // the pixel this distance belongs to
        float3 s = float3((suv.x * 2 - 1) * sz / proj.x, (1 - suv.y * 2) * sz / proj.y, sz) - p;
        float dist = length(s);
        float ao = max(dot(n, s / max(dist, 1e-4)) - params.z, 0) * saturate(1 - dist / params.x);
        // Empty pixels (sky, beyond the far plane) occlude nothing: read as a surface at the far plane they would shade the ground along the horizon in a
        // dark band. Nor does anything outside the screen: its depth is not known, and the border's depth in its place shades the screen's edges.
        bool known = sz < 1e5 && all(abs(suv - 0.5) <= 0.5);
        occlusion += known ? ao : 0;
    }
    occlusion = saturate(occlusion / 12 * params.y);
    occlusion *= saturate(1 - p.z / params.w);                   // fade out with distance
    occlusion *= saturate((fogFade.y - p.z) / max(fogFade.y - fogFade.x, 1e-3));   // and into the fog: the fog colour stays the fog colour
    // Pack two lobes into the unused channels for the same bilateral blur as AO.
    // A distant or empty pixel has neither lobe. Reject depth jumps at silhouettes.
    float2 lobes = 0;
    if (fogFade.w > .5) {
        float3 wn = float3(dot(axisX.xyz,n), dot(axisY.xyz,n), dot(axisZ.xyz,n));
        float visibility = 1 - smoothstep(fogFade.x, fogFade.y, p.z);
        visibility *= 1 - smoothstep(.015, .045, max(abs(a.z), abs(b.z)) / p.z);
        float sun = saturate(dot(wn, normalize(float3(-.62,.70,.35))));
        lobes = float2(sun, saturate(.52 + .48 * wn.y)) * visibility;
    }
    return float4(1 - occlusion, ViewZ(d) / 128, lobes);
}

float4 Blur(float2 uv) {
    float4 c = tex2Dlod(aoTex, float4(uv, 0, 0));
    float3 sum = c.rba;
    float wsum = 1;
    for (int i = -4; i <= 4; ++i) {
        if (i == 0) continue;
        float4 s = tex2Dlod(aoTex, float4(uv + blurDir.xy * i, 0, 0));
        float w = exp(-i * i / 8.0) * saturate(1 - abs(s.g - c.g) * 128 / max(c.g * 128 * blurDir.z, 0.05));
        sum += s.rba * w;
        wsum += w;
    }
    return float4(sum.x / wsum, c.g, sum.yz / wsum);
}
float4 BlurPS(float2 uv : TEXCOORD0) : COLOR { return Blur(uv); }

// The second blur and the shadow's last step in one: what is left of the shadow behind smoke, a spell or a name (mods/postfx/veil.h; the picture's alpha is the
// share of the surface that can still be seen). DarkenPS multiplies it into the picture (blend state).
sampler2D pictureTex : register(s2);
float4 BlurSeenPS(float2 uv : TEXCOORD0) : COLOR {
    float4 c = Blur(uv);
    c.r = lerp(1, c.r, tex2Dlod(pictureTex, float4(uv, 0, 0)).a);
    return c;
}
// The depth of the world into a second depth buffer (post.cpp, SplitDepth). A pixel shader has to write a colour too; it is masked out.
void DepthPS(float2 uv : TEXCOORD0, out float4 colour : COLOR0, out float depth : DEPTH) {
    colour = 0;
    depth = DepthAt(uv);
}

float4 DarkenPS(float2 uv : TEXCOORD0) : COLOR { return float4(tex2Dlod(aoTex, float4(uv, 0, 0)).rrr, 1); }

// The small material field is in view space. Empty pixels have z=0.
sampler2D materialMap : register(s2);
sampler2D localMap : register(s3);  // bins, reduced lights, then irradiance
sampler2D mirrorMap : register(s4); // resolved world, then reflected colour
sampler2D glowMap : register(s5);
sampler2D sceneDepth : register(s6);
float4 veil : register(c10);  // x: 1 = the alpha of the scene copy is the share of the surface that an effect leaves visible
float4 mood : register(c9); // DS2 fog colour, auxiliary field available
static const float2 grid = float2(384,216);

float4 emitter(float2 uv) {
    float4 m = tex2Dlod(materialMap,float4(uv,0,0));
    float z = ViewZ(DepthAt(uv));
    // Ignore sources hidden behind a closer draw. The two rasters differ in resolution.
    return m.a>0 && abs(m.a-z)<max(.045,z*.016) ? m : 0;
}

// Four source tiles. Position and RGB halves use identical area weights.
// Keep four regions per emitter so elongated weapons do not become one bulb.
sampler2D moments : register(s7);
sampler2D casters : register(s8);
float4 owners[4] : register(c11); // world origins transformed to view space, fade
float4 shadowTiles[4] : register(c15); // origin offset in world axes, active

float4 BinPS(float2 uv:TEXCOORD0):COLOR {
    float2 start=floor(uv*float2(32,64))*12;
    float4 sum=0;
    [loop] for(int y=0;y<12;y++) {
        [loop] for(int x=0;x<12;x++)
            sum+=tex2Dlod(moments,float4((start+float2(x,y)+.5)/float2(384,768),0,0));
    }
    return sum;
}
float4 MergePS(float2 uv:TEXCOORD0):COLOR {
    float2 start=floor(uv*float2(4,8))*8;
    float4 sum=0;
    [loop] for(int y=0;y<8;y++) {
        [loop] for(int x=0;x<8;x++)
            sum+=tex2Dlod(localMap,float4((start+float2(x,y)+.5)/float2(32,64),0,0));
    }
    if(uv.x<.5) sum.xyz/=max(sum.w,1e-6);
    return sum;
}

float3 safeUnit(float3 v) { return v*rsqrt(max(dot(v,v),1e-12)); }
float3 normalAt(float2 uv,float3 p) {
    float2 d=1/grid;
    float3 a=ViewPos(uv+float2(d.x,0))-p, b=p-ViewPos(uv-float2(d.x,0));
    float3 c=ViewPos(uv+float2(0,d.y))-p, e=p-ViewPos(uv-float2(0,d.y));
    return safeUnit(cross(abs(a.z)<abs(b.z)?a:b,abs(c.z)<abs(e.z)?c:e));
}
float3 toWorldDir(float3 v) {
    return float3(dot(axisX.xyz,v),dot(axisY.xyz,v),dot(axisZ.xyz,v));
}
float3 toEyeDir(float3 v) {
    return v.x*axisX.xyz+v.y*axisY.xyz+v.z*axisZ.xyz;
}

// Test a receiver-to-light segment against posed surfaces, including those
// behind the camera. Choose the projection most perpendicular to the ray.
// Two opposing depth layers retain the entry and exit surfaces. No assumed
// solid volume between the two (e.g. a gap between an arm and the chest).
float transmission(float3 p,float3 ray,float distance,int slot) {
    float3 a=abs(ray);
    int face=a.x>a.y && a.x>a.z ? 0 : (a.y>a.z ? 1 : 2);
    float3 stepDir=ray/max(distance,.001);
    float skip=.082;
    float travel=distance-skip-.075;
    if(travel<=0) return 1;
    float block=0;
    float4 tile=shadowTiles[slot];
    [loop] for(int j=0;j<18;j++) {
        if(block>=1) break;
        float t=skip+travel*(j+.5)/18;
        float3 q=p+stepDir*t+tile.xyz;
        float2 plane=(face==0?q.yz:(face==1?q.zx:q.xy))*.125+.5;
        [branch] if(tile.w>0 && all(abs(plane-.5)<.498)) {
            float2 st=(plane+float2(face,slot))/float2(6,4);
            float4 f=tex2Dlod(casters,float4(st,0,0));
            float4 b=tex2Dlod(casters,float4(st+float2(.5,0),0,0));
            float w=.034+travel*.028;
            float hit=min(length(f.xyz-q)+(1-f.w)*8,length(b.xyz-q)+(1-b.w)*8);
            block=max(block,1-smoothstep(w*.47,w,hit));
        }
        // Supplement the orthographic layers with visible stock scenery.
        float3 eye=owners[slot].xyz+toEyeDir(q-tile.xyz);
        float2 uv=.5+eye.xy*proj.xy*float2(.5,-.5)/max(eye.z,.1);
        if(eye.z>.15 && all(abs(uv-.5)<.497)) {
            float dz=eye.z-ViewPos(uv).z;
            block=max(block,smoothstep(.012,.048,dz)*(1-smoothstep(.095,.19,dz)));
        }
    }
    return 1-.87*block;
}

float4 LightPS(float2 uv:TEXCOORD0):COLOR {
    float3 p=ViewPos(uv), n=normalAt(uv,p);
    float3 sum=0;
    [loop] for(int slot=0;slot<4;slot++) {
        float4 owner=owners[slot];
        [branch] if(owner.w<=0 || distance(owner.xyz,p)>8) continue;
        float3 receiver=toWorldDir(p-owner.xyz);
        [loop] for(int i=0;i<4;i++) {
            float2 q=(float2(i%2,slot*2+i/2)+.5)/float2(4,8);
            float4 source=tex2Dlod(localMap,float4(q,0,0));
            float3 ray=source.xyz-receiver;
            float d2=dot(ray,ray);
            [branch] if(source.w>.00001 && d2<5.76) {
                float3 energy=tex2Dlod(localMap,float4(q+float2(.5,0),0,0)).rgb;
                float diffuse=saturate(dot(n,safeUnit(toEyeDir(ray)))*.72+.28);
                float falloff=saturate(1-d2/5.76);
                float shade=transmission(receiver,ray,sqrt(d2),slot);
                sum+=energy*owner.w*shade*(.27+.73*diffuse)*falloff*falloff/(.105+d2);
            }
        }
    }
    return float4(1-exp(-sum*(82./512)),p.z);
}


// Blur only actual visible emission. Ordinary white surfaces never seed the halo.
float4 BloomPS(float2 uv:TEXCOORD0):COLOR {
    float3 glow=0;
    [loop] for(int i=-10;i<=10;i++) {
        float2 q=uv+float2(i,0)/grid;
        glow+=emitter(q).rgb*exp(-i*i/18.);
    }
    return float4(glow/7.52,1);
}

float4 HaloPS(float2 uv:TEXCOORD0):COLOR {
    float3 halo=0;
    [loop] for(int i=-10;i<=10;i++) {
        halo+=tex2Dlod(glowMap,float4(uv+float2(0,i)/grid,0,0)).rgb*exp(-i*i/18.);
    }
    return float4(halo/7.52,1);
}

// Short screen-space reflection rays for surfaces with an authored gloss weight.
// Stop at the screen edge, miss on thin air, soften the hit with nearby samples.
float4 ReflectPS(float2 uv:TEXCOORD0):COLOR {
    float4 m=tex2Dlod(materialMap,float4(uv,0,0));
    float3 p=ViewPos(uv);
    if(m.w>=0 || m.b<.01 || abs(p.z+m.w)>max(.04,.014*p.z)) return 0;
    float3 n=float3(m.xy,-sqrt(saturate(1-dot(m.xy,m.xy))));
    float3 ray=reflect(safeUnit(p),n);
    float fresnel=pow(1-saturate(dot(n,safeUnit(-p))),3);
    float3 tint=lerp(float3(.28,.31,.36),mood.rgb,.45);
    float weight=.045+.21*fresnel;
    [loop] for(int i=1;i<=14;i++) {
        float3 pt=p+n*.025+ray*(.024*i*i);
        if(pt.z<.25) break;
        float2 t=.5+pt.xy*proj.xy*float2(.5,-.5)/pt.z;
        if(any(abs(t-.5)>.495)) break;
        float dz=pt.z-ViewPos(t).z;
        if(dz>0 && dz<.07+.024*i) {
            float2 d=(1.1-.8*m.b)/grid;
            float3 a=tex2Dlod(mirrorMap,float4(t+d,0,0)).rgb;
            float3 b=tex2Dlod(mirrorMap,float4(t-d,0,0)).rgb;
            float3 c=tex2Dlod(mirrorMap,float4(t+float2(d.x,-d.y),0,0)).rgb;
            float3 e=tex2Dlod(mirrorMap,float4(t+float2(-d.x,d.y),0,0)).rgb;
            tint=(a+b+c+e)*.25;
            weight+=.26;
            break;
        }
    }
    return float4(tint*m.b*weight,p.z);
}

float4 ApplyPS(float2 uv : TEXCOORD0) : COLOR {
    float4 field=tex2Dlod(aoTex,float4(uv,0,0));
    float4 scene=tex2Dlod(depthTex,float4(uv,0,0));
    // Smoke, a spell or a name in front of the surface: the shadow belongs to what is behind it (mods/postfx/veil.h).
    float seen=veil.x>.5 ? scene.a : 1;
    field.r=lerp(1,field.r,seen);
    if(fogFade.w<.5) return float4(field.rrr,1);
    float3 c=scene.rgb;
    float3 key=field.b*float3(.61,.44,.25);
    float3 sky=field.a*float3(.035,.095,.20);
    float luma=dot(mood.rgb,float3(.299,.587,.114));
    float3 climate=lerp(1,clamp(mood.rgb/max(luma,.07),.55,1.55),.62);
    float3 gain=(key*climate+sky*lerp(1,climate,.5))*(.59+.88*luma)*field.r*field.r*seen;
    float3 result=c*field.r+c*(1-c)*gain;
    [branch] if(mood.a>.5) {
        float z=ViewZ(tex2Dlod(sceneDepth,float4(uv+depthOffset,0,0)).r);
        float2 f=frac(uv*grid-.5);
        float3 cast=0, mirror=0, halo=0;
        float weight=0;
        [unroll] for(int j=0;j<4;j++) {
            float2 o=float2(j%2,j/2);
            float2 t=uv+(o-f)/grid;
            float2 k=lerp(1-f,f,o);
            float4 L=tex2Dlod(localMap,float4(t,0,0));
            float4 R=tex2Dlod(mirrorMap,float4(t,0,0));
            float w=k.x*k.y*saturate(1-abs(z-L.a)/max(.09,z*.03));
            cast+=L.rgb*w;
            halo+=tex2Dlod(glowMap,float4(t,0,0)).rgb*k.x*k.y;
            weight+=w;
            mirror+=R.rgb*k.x*k.y*saturate(1-abs(z-R.a)/max(.04,z*.015));
        }
        cast/=max(weight,.15);
        float fade=1-smoothstep(fogFade.x,fogFade.y,z);
        float3 bounce=cast*(.15+.95*sqrt(c))*lerp(.52,1,field.r);
        // The same inlay can seed all three terms. Roll off strong combined
        // contributions smoothly so red engraving survives next to the hot core.
        float3 added=fade*(bounce+mirror)+halo*1.13;
        float3 high=max(added-.52,0);
        added=min(added,.52)+.43*high/(.43+high);
        result+=(1-result)*added;
    }
    return float4(result,scene.a);
}

float4 DebugPS(float2 uv : TEXCOORD0) : COLOR {
    if (debug.x > 1.5) {                                         // debug-zpack: linear view depth in 1/65536 m as a 24-bit number in RGB
        float d = DepthAt(uv);                                  // (for offline analysis; white = nothing drawn). Needs AntiAliasing=off
        if (d >= 0.99999) return float4(1, 1, 1, 1);             // and Sharpen=0: later passes would blend the packed values.
        float v = min(ViewZ(d), 255.0) * 65536.0;
        float hi = floor(v / 65536.0), mid = floor((v - hi * 65536.0) / 256.0), lo = floor(v - hi * 65536.0 - mid * 256.0);
        return float4(hi, mid, lo, 255) / 255.0;
    }
    if (debug.x > 0.5) {
        float z = ViewZ(DepthAt(uv));
        return float4(frac(z / 10), saturate(z / 80), 0, 1);     // depth bands every 10 m, ramp to 80 m
    }
    float ao = tex2Dlod(aoTex, float4(uv, 0, 0)).r;
    return float4(ao, ao, ao, 1);
}
