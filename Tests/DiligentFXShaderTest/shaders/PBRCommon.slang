#include "HLSLDefinitions.fxh"
#include "PBR_Shading.fxh"

export __extern_cpp float DotSat(float3 A, float3 B)
{
    return dot_sat(A, B);
}

export __extern_cpp float Pow5Scalar(float X)
{
    return pow5(X);
}

export __extern_cpp float3 Pow5RGB(float3 X)
{
    return pow5(X);
}

export __extern_cpp float3 Lambertian(float3 Color)
{
    return LambertianDiffuse(Color);
}

export __extern_cpp float SchlickScalar(float VdotH, float F0, float F90)
{
    return SchlickReflection(VdotH, F0, F90);
}

export __extern_cpp float3 SchlickRGB(float VdotH, float3 F0, float3 F90)
{
    return SchlickReflection(VdotH, F0, F90);
}

export __extern_cpp float BaseDielectricF0(float IOR)
{
    return GetBaseDielectricF0(IOR);
}

export __extern_cpp float UnreflectedEnergy(float3 Reflectance, float Scale)
{
    return GetUnreflectedEnergy(Reflectance, Scale);
}

export __extern_cpp struct Angles
{
    __extern_cpp float3 N;
    __extern_cpp float3 V;
    __extern_cpp float3 L;
    __extern_cpp float3 H;
    __extern_cpp float  NdotL;
    __extern_cpp float  NdotV;
    __extern_cpp float  NdotH;
    __extern_cpp float  LdotH;
    __extern_cpp float  VdotH;
};

export __extern_cpp Angles EvaluateAngles(float3 PointToLight, float3 Normal, float3 View)
{
    AngularInfo Info = GetAngularInfo(PointToLight, Normal, View);
    return {Info.N, Info.V, Info.L, Info.H, Info.NdotL, Info.NdotV, Info.NdotH, Info.LdotH, Info.VdotH};
}
