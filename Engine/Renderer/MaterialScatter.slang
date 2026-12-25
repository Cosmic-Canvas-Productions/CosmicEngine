#pragma once

// KHR_materials_scatter uses the apparent multiple-scattering color.
// Convert it to the probability of surviving one extinction event via
// the Kulla–Conty mapping. Keep exact black even at grazing anisotropy.
float3 singleScatterAlbedo(float4 scatter,float g) {
    float3 rho=saturate(scatter.rgb*scatter.a);
    // Rationalize 1-s before forming 1-s^2. The numerator is
    // (9.59217+41.6808*r+17.7126*r^2) - (3.09712+4.20863*r)^2
    // expanded at high precision. Direct subtraction erases dark
    // colors at strong positive anisotropy.
    float3 root=sqrt(9.59217+rho*(41.6808+17.7126*rho));
    float3 delta=.0000177056+rho*(15.6115357088+.0000335231*rho);
    float3 t=saturate(delta/(root+3.09712+4.20863*rho));
    float3 loss=t*(2-t);
    return select(rho>0,saturate(loss/((1-g)+g*loss)),float3(0));
}

// Extinction per authored attenuation distance, in natural log units.
// A zero component denotes complete extinction. Keep the optical depth
// finite for exponential sampling in the single-precision ray path.
float3 materialExtinction(float4 attenuation) {
    if (attenuation.a>=3.40282346e38) return 0;
    return -log(max(attenuation.rgb,1e-38));
}

// The raster path has one thickness measurement along the refracted
// ray. Solve the coupled forward/backward transport equations through
// that finite slab, separating the unscattered ray from diffuse light.
// Scale the hyperbolic functions by exp(-x) to avoid overflow in dense
// media and use the analytic conservative limit at zero absorption.
void scatterSlab(float3 extinction,float3 albedo,float g,out float3 front,out float3 back) {
    float3 b=albedo*(.5*(1-g));
    float3 a=(1-albedo)+b;
    float3 lambda=sqrt(max(0,(1-albedo)*(a+b)));
    float3 x=lambda*extinction;
    float3 e=exp(-x);
    float3 p=.5*(1+e*e);
    float3 small=min(x,.001);
    float3 q=select(x<.001,extinction*(1-small+(2.0/3)*small*small),
                    .5*(1-e*e)/max(lambda,1e-30));
    float3 inv=rcp(p+a*q);
    front=b*q*inv;
    back=max(0,e*inv-exp(-extinction));
}

// Sample one of the three exponential free paths with equal probability.
// Weight by the full mixture PDF in both branches. A zero-extinction
// channel contributes unit survival mass and no collision density.
bool scatterFreePath(float4 attenuation,float3 albedo,float maximum,float2 sampleUV,
                     out float distance,out float3 weight) {
    float3 extinction=materialExtinction(attenuation);
    float rate=extinction[min(2u,uint(3*sampleUV.x))];
    float units=maximum/attenuation.a;
    float optical=-log(max(1-sampleUV.y,1e-30));
    bool hit=rate>0 && optical<rate*units;
    float step=hit ? optical/rate : min(units,3.40282346e38);
    float3 survival=exp(-step*extinction);
    float3 density=hit ? extinction*survival : survival;
    float mean=(density.r+density.g+density.b)/3;
    weight=mean>0 ? (hit ? albedo*density : density)/mean : float3(0);
    distance=hit ? min(step*attenuation.a,maximum) : maximum;
    return hit;
}
