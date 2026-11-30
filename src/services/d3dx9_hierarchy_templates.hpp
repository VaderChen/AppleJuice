#pragma once
namespace x64arm::d3d9_xfile {
// 階層節點與客體自訂節點共用 ID3DXFile 的模板登錄及序列化流程。
inline const Templates &hierarchy_templates() {
    static const Templates templates = [] {
        constexpr std::string_view text = R"(xof 0303txt 0032
template Header { <3d82ab43-62da-11cf-ab39-0020af71e433> WORD major; WORD minor; DWORD flags; }
template Vector { <3D82AB5E-62DA-11cf-AB39-0020AF71E433> FLOAT x; FLOAT y; FLOAT z; }
template MeshFace { <3D82AB5F-62DA-11cf-AB39-0020AF71E433> DWORD nFaceVertexIndices; array DWORD faceVertexIndices[nFaceVertexIndices]; }
template Mesh { <3D82AB44-62DA-11cf-AB39-0020AF71E433> DWORD nVertices; array Vector vertices[nVertices]; DWORD nFaces; array MeshFace faces[nFaces]; [...] }
template ColorRGBA { <35FF44E0-6C7C-11cf-8F52-0040333594A3> FLOAT red; FLOAT green; FLOAT blue; FLOAT alpha; }
template ColorRGB { <D3E16E81-7835-11cf-8F52-0040333594A3> FLOAT red; FLOAT green; FLOAT blue; }
template Material { <3D82AB4D-62DA-11cf-AB39-0020AF71E433> ColorRGBA faceColor; FLOAT power; ColorRGB specularColor; ColorRGB emissiveColor; [...] }
template TextureFilename { <A42790E1-7810-11cf-8F52-0040333594A3> STRING filename; }
template MeshMaterialList { <F6F23F42-7686-11cf-8F52-0040333594A3> DWORD nMaterials; DWORD nFaceIndexes; array DWORD faceIndexes[nFaceIndexes]; [Material <3D82AB4D-62DA-11cf-AB39-0020AF71E433>] }
template Matrix4x4 { <F6F23F45-7686-11cf-8F52-0040333594A3> array FLOAT matrix[16]; }
template XSkinMeshHeader { <3CF169CE-FF7C-44ab-93C0-F78F62D172E2> WORD nMaxSkinWeightsPerVertex; WORD nMaxSkinWeightsPerFace; WORD nBones; }
template SkinWeights { <6F0D123B-BAD2-4167-A0D0-80224F25FABB> STRING transformNodeName; DWORD nWeights; array DWORD vertexIndices[nWeights]; array FLOAT weights[nWeights]; Matrix4x4 matrixOffset; }
template Frame { <3D82AB46-62DA-11CF-AB39-0020AF71E433> [...] }
template FrameTransformMatrix { <F6F23F41-7686-11cf-8F52-0040333594A3> Matrix4x4 matrix; }
template MeshNormals { <F6F23F43-7686-11cf-8F52-0040333594A3> DWORD n; array Vector values[n]; DWORD f; array MeshFace faces[f]; }
template IndexedColor { <1630B820-7842-11cf-8F52-0040333594A3> DWORD index; ColorRGBA color; }
template MeshVertexColors { <1630B821-7842-11cf-8F52-0040333594A3> DWORD n; array IndexedColor colors[n]; }
template Coords2d { <F6F23F44-7686-11cf-8F52-0040333594A3> FLOAT u; FLOAT v; }
template MeshTextureCoords { <F6F23F40-7686-11cf-8F52-0040333594A3> DWORD n; array Coords2d coords[n]; }
template Patch { <A3EB5D44-FC22-429D-9AFB-3221CB9719A6> DWORD n; array DWORD controls[n]; }
template PatchMesh9 { <B9EC94E1-B9A6-4251-BA18-94893F02C0EA> DWORD type; DWORD degree; DWORD basis; DWORD n; array Vector vertices[n]; DWORD f; array Patch patches[f]; [...] }
template AnimTicksPerSecond { <9E415A43-7BA6-4a73-8743-B73D47E88476> DWORD ticks; }
template AnimationSet { <3D82AB50-62DA-11cf-AB39-0020AF71E433> [ Animation ] }
template Animation { <3D82AB4F-62DA-11cf-AB39-0020AF71E433> [...] }
template AnimationKey { <10DD46A8-775B-11CF-8F52-0040333594A3> DWORD type; DWORD n; array TimedFloatKeys keys[n]; }
template TimedFloatKeys { <F406B180-7B3B-11cf-8F52-0040333594A3> DWORD time; FloatKeys values; }
template VertexElement { <f752461c-1e23-48f6-b9f8-8350850f336f> DWORD Type; DWORD Method; DWORD Usage; DWORD UsageIndex; }
template DeclData { <bf22e553-292c-4781-9fea-62bd554bdd93> DWORD nElements; array VertexElement Elements[nElements]; DWORD nDWords; array DWORD data[nDWords]; }
template FVFData { <b6e70a0e-8ef9-4e83-94ad-ecc8b0c04897> DWORD dwFVF; DWORD nDWords; array DWORD data[nDWords]; }
template PMAttributeRange { <917e0427-c61e-4a14-9c64-afe65f9e9844> DWORD iFaceOffset; DWORD nFacesMin; DWORD nFacesMax; DWORD iVertexOffset; DWORD nVerticesMin; DWORD nVerticesMax; }
template PMVSplitRecord { <574ccc14-f0b3-4333-822d-93e8a8a08e4c> DWORD iFaceCLW; DWORD iVlrOffset; DWORD iCode; }
template PMInfo { <b6c3e656-ec8b-4b92-9b62-681659522947> DWORD nAttributes; array PMAttributeRange attributeRanges[nAttributes]; DWORD nMaxValence; DWORD nMinLogicalVertices; DWORD nMaxLogicalVertices; DWORD nVSplits; array PMVSplitRecord splitRecords[nVSplits]; DWORD nAttributeMispredicts; array DWORD attributeMispredicts[nAttributeMispredicts]; }
template VertexDuplicationIndices { <b8d65549-d7c9-4995-89cf-53a9a8b031e3> DWORD nIndices; DWORD nOriginalVertices; array DWORD indices[nIndices]; }
template FloatKeys { <10DD46A9-775B-11cf-8F52-0040333594A3> DWORD n; array FLOAT values[n]; }
)";
        return DocumentParser(std::span(reinterpret_cast<const std::uint8_t *>(text.data()), text.size()), {})
            .parse()
            .templates;
    }();
    return templates;
}
} // namespace x64arm::d3d9_xfile
