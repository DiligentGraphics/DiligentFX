#ifndef _IRIDESCENCE_FXH_
#define _IRIDESCENCE_FXH_

// Assume air interface for top
// Note: We don't handle the case fresnel0 == 1
float3 Fresnel0ToIor(float3 Fresnel0) 
{
    float3 sqrtF0 = sqrt(Fresnel0);
    return (float3(1.0, 1.0, 1.0) + sqrtF0) / (float3(1.0, 1.0, 1.0) - sqrtF0);
}

float  Sqr(float  v) { return v * v; }
float3 Sqr(float3 v) { return v * v; }

// Conversion F0/IOR
float3 IorToFresnel0(float3 TransmittedIor, float IncidentIor)
{
    return Sqr((TransmittedIor - float3(IncidentIor, IncidentIor, IncidentIor)) / 
               (TransmittedIor + float3(IncidentIor, IncidentIor, IncidentIor))
              );
}

// ior is a value between 1.0 and 3.0. 1.0 is air interface
float IorToFresnel0(float TransmittedIor, float IncidentIor) 
{
    return Sqr((TransmittedIor - IncidentIor) / (TransmittedIor + IncidentIor));
}

// Fresnel equations for dielectric/dielectric interfaces.
// Ref: https://belcour.github.io/blog/research/publication/2017/05/01/brdf-thin-film.html
// Evaluation XYZ sensitivity curves in Fourier space
float3 EvalSensitivity(float OPD, float3 shift)
{
    float phase = 2.0 * PI * OPD * 1.0e-9; // OPD in nm, phase in rad
    float3 val = float3(5.4856e-13, 4.4201e-13, 5.2481e-13);
    float3 pos = float3(1.6810e+06, 1.7953e+06, 2.2084e+06);
    float3 var = float3(4.3278e+09, 9.3046e+09, 6.6121e+09);

    float3 xyz = val * sqrt(2.0 * PI * var) * cos(pos * phase + shift) * exp(-Sqr(phase) * var);
    xyz.x += 9.7470e-14 * sqrt(2.0 * PI * 4.5282e+09) * cos(2.2399e+06 * phase + shift[0]) * exp(-4.5282e+09 * Sqr(phase));
    xyz /= 1.0685e-7;

    float3 srgb = float3(
         3.2404542 * xyz.x - 1.5371385 * xyz.y - 0.4985314 * xyz.z,
        -0.9692660 * xyz.x + 1.8760108 * xyz.y + 0.0415560 * xyz.z,
         0.0556434 * xyz.x - 0.2040259 * xyz.y + 1.0572252 * xyz.z
    );
    return srgb;
}

// The outer interface and the optical path through the film are common to both base materials.
struct IridescenceFilm
{
    float IOR;
    float cosTheta2;
    float R12;
    float T121;
    float phi21;
    float OPD;
};

float3 EvalIridescenceForBase(in IridescenceFilm film, float3 baseF0)
{
    // Second interface
    float3 baseIOR = Fresnel0ToIor(clamp(baseF0, 0.0, 0.9999)); // guard against 1.0
    float3 R1 = IorToFresnel0(baseIOR, film.IOR);
    float3 R23 = SchlickReflection(film.cosTheta2, R1, float3(1.0, 1.0, 1.0));
    float3 phi23 = float3(0.0, 0.0, 0.0);
    if (baseIOR[0] < film.IOR) phi23[0] = PI;
    if (baseIOR[1] < film.IOR) phi23[1] = PI;
    if (baseIOR[2] < film.IOR) phi23[2] = PI;

    // Phase shift
    float3 phi = float3(film.phi21, film.phi21, film.phi21) + phi23;

    // Compound terms
    float3 R123 = clamp(film.R12 * R23, 1e-5, 0.9999);
    float3 r123 = sqrt(R123);
    float3 Rs = Sqr(film.T121) * R23 / (float3(1.0, 1.0, 1.0) - R123);

    // Reflectance term for m = 0 (DC term amplitude)
    float3 I = film.R12 + Rs;

    // Reflectance term for m > 0 (pairs of diracs)
    float3 Cm = Rs - float3(film.T121, film.T121, film.T121);
    for (int m = 1; m <= 2; ++m)
    {
        Cm *= r123;
        float3 Sm = 2.0 * EvalSensitivity(float(m) * film.OPD, float(m) * phi);
        I += Cm * Sm;
    }

    // Since out of gamut colors might be produced, negative color values are clamped to 0.
    return max(I, float3(0.0, 0.0, 0.0));
}

float3 EvalIridescence(in  float  outsideIOR,
                       in  float  eta2,
                       in  float  cosTheta1,
                       in  float  thinFilmThickness,
                       in  float3 baseF0,
                       in  float3 metallicF0,
                       in  float  metallic,
                       out float3 dielectricFresnel)
{
    // Force iridescenceIor -> outsideIOR when thinFilmThickness -> 0.0
    float iridescenceIor = lerp(outsideIOR, eta2, smoothstep(0.0, 0.03, thinFilmThickness));
    // Evaluate the cosTheta on the base layer (Snell law)
    float sinTheta2Sq = Sqr(outsideIOR / iridescenceIor) * (1.0 - Sqr(cosTheta1));

    // Handle TIR:
    float cosTheta2Sq = 1.0 - sinTheta2Sq;
    dielectricFresnel = float3(1.0, 1.0, 1.0);
    if (cosTheta2Sq < 0.0)
        return dielectricFresnel;

    // First interface
    float R0 = IorToFresnel0(iridescenceIor, outsideIOR);
    float phi12 = iridescenceIor < outsideIOR ? PI : 0.0;

    IridescenceFilm film;
    film.IOR       = iridescenceIor;
    film.cosTheta2 = sqrt(cosTheta2Sq);
    film.R12       = SchlickReflection(cosTheta1, R0, 1.0);
    film.T121      = 1.0 - film.R12;
    film.phi21     = PI - phi12;
    film.OPD       = 2.0 * iridescenceIor * thinFilmThickness * film.cosTheta2;

    // Only partially metallic surfaces need both thin-film responses.
    float3 F = EvalIridescenceForBase(film, metallic == 1.0 ? metallicF0 : baseF0);
    // Save the response before mixing. Pure metals do not use the dielectric output.
    dielectricFresnel = F;
    if (metallic > 0.0 && metallic < 1.0)
    {
        float3 metallicFresnel = EvalIridescenceForBase(film, metallicF0);
        F = lerp(F, metallicFresnel, metallic);
    }
    return F;
}

#endif // _IRIDESCENCE_FXH_
