// The selected stream drives coverage. The other stream can supply base alpha.
void main(in  float2 SelectedUV : ATTRIB0,
          in  float2 OtherUV    : ATTRIB1,
          out float4 Pos        : SV_Position,
          out float4 UV         : TEX_COORD)
{
    Pos = float4(SelectedUV * 2.0 - 1.0, 0.0, 1.0);
    UV  = float4(SelectedUV, OtherUV);
}
