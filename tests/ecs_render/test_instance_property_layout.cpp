#include "ecs_render/generated/instance_properties.h"
#include "ecs_render/graphics_archetype.h"
#include "ecs_render/instance_property_layout.h"
#include "ecs_render/material_property_registry.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

using namespace hbg;
using namespace hbg::ecs_render;

namespace {

bool sameProperties(const std::span<const AttributeProperty> lhs,
                    const std::span<const AttributeProperty> rhs) {
    return lhs.size() == rhs.size() && std::equal(lhs.begin(), lhs.end(), rhs.begin());
}

} // namespace

TEST_CASE("InstancePropertyLayout packs properties into vec4 attributes") {
    const std::vector<InstanceProperty> properties{
        InstanceProperty{30, 12, 12, 3},
        InstanceProperty{10, 16, 16, 1},
        InstanceProperty{20, 4, 4, 2},
        InstanceProperty{40, 4, 4, 4},
        InstanceProperty{50, 4, 4, 5},
    };

    const InstancePropertyLayout layout(properties);
    REQUIRE(layout.valid());
    REQUIRE(layout.properties().size() == 5);
    CHECK(layout.properties()[0].nameId == 10);
    CHECK(layout.properties()[0].byteOffset == 0);
    CHECK(layout.properties()[1].byteOffset == 16);
    CHECK(layout.properties()[2].byteOffset == 20);
    CHECK(layout.properties()[3].byteOffset == 32);
    CHECK(layout.properties()[4].byteOffset == 36);
    CHECK(layout.byteSize() == 40);
    CHECK(layout.vec4Count() == 3);
    CHECK(layout.layoutId() != 0);

    const AttributeProperty* metallic = layout.findByName(20);
    REQUIRE(metallic != nullptr);
    CHECK(metallic->byteOffset == 16);
    CHECK(layout.findByName(999) == nullptr);
    CHECK(layout.findByType(3) != nullptr);
    CHECK(layout.findByType(999) == nullptr);
}


TEST_CASE("generated instance property texel table matches built-in layout") {
    const std::vector<InstanceProperty> properties{
        InstanceProperty{materialPropertyNameId("_BaseColor"), 16, 16, 1},
        InstanceProperty{materialPropertyNameId("_EmissiveColor"), 12, 12, 2},
        InstanceProperty{materialPropertyNameId("_AlphaCutoff"), 4, 4, 3},
        InstanceProperty{materialPropertyNameId("_Metallic"), 4, 4, 4},
        InstanceProperty{materialPropertyNameId("_Smoothness"), 4, 4, 5},
    };
    const InstancePropertyLayout layout(properties);
    REQUIRE(layout.valid());
    CHECK(layout.customPropertyCount() == 0);
    CHECK(layout.textureTexelIndex(materialPropertyNameId("_BaseColor")) ==
          hbg::ecs_render::generated::kBaseColorTexel);
    CHECK(layout.textureTexelIndex(materialPropertyNameId("_EmissiveColor")) ==
          hbg::ecs_render::generated::kEmissiveColorTexel);
    CHECK(layout.textureTexelIndex(materialPropertyNameId("_AlphaCutoff")) ==
          hbg::ecs_render::generated::kAlphaCutoffTexel);
    CHECK(layout.textureTexelIndex(materialPropertyNameId("_Metallic")) ==
          hbg::ecs_render::generated::kMetallicTexel);
    CHECK(layout.textureTexelIndex(materialPropertyNameId("_Smoothness")) ==
          hbg::ecs_render::generated::kSmoothnessTexel);
    CHECK(hbg::ecs_render::generated::kBuiltinTexelCount == 16);
    CHECK(layout.textureTexelIndex(materialPropertyNameId("unity_SHCoefficients")) ==
          hbg::ecs_render::generated::kUnitySHCoefficientsTexel);
    CHECK(layout.textureTexelIndex(materialPropertyNameId("unity_LODFade")) ==
          hbg::ecs_render::generated::kUnityLODFadeTexel);

    const InstancePropertyLayout withCustom(
        std::vector<InstanceProperty>{InstanceProperty{1234, 16, 16, 6}});
    REQUIRE(withCustom.valid());
    CHECK(withCustom.customPropertyCount() == 1);
    CHECK(withCustom.textureTexelIndex(1234) ==
          hbg::ecs_render::generated::kBuiltinTexelCount);
}

TEST_CASE("InstancePropertyLayout is stable across input order and archetype conversion") {
    const std::vector<InstanceProperty> a{
        InstanceProperty{20, 4, 4, 2},
        InstanceProperty{10, 16, 16, 1},
    };
    const std::vector<InstanceProperty> b{
        InstanceProperty{10, 16, 16, 1},
        InstanceProperty{20, 4, 4, 2},
    };

    const InstancePropertyLayout first(a);
    const InstancePropertyLayout second(b);
    REQUIRE(first.valid());
    REQUIRE(second.valid());
    CHECK(sameProperties(first.properties(), second.properties()));
    CHECK(first.layoutId() == second.layoutId());

    const GraphicsArchetype archetype(a, 64);
    const InstancePropertyLayout fromArchetype = InstancePropertyLayout::fromArchetype(archetype);
    CHECK(sameProperties(fromArchetype.properties(), first.properties()));
    CHECK(fromArchetype.layoutId() == first.layoutId());

    const InstancePropertyLayout different(
        std::vector<InstanceProperty>{InstanceProperty{10, 16, 16, 1}});
    CHECK(different.layoutId() != first.layoutId());
}

TEST_CASE("InstancePropertyLayout supports the vec4 attribute and texture budgets") {
    std::vector<InstanceProperty> eight;
    for (std::uint32_t i = 0; i < 8; ++i) {
        eight.push_back(InstanceProperty{i + 1, 16, 16, i + 1});
    }
    const InstancePropertyLayout maxLayout(eight);
    CHECK(maxLayout.valid());
    CHECK(maxLayout.byteSize() == 128);
    CHECK(maxLayout.vec4Count() == 8);
    CHECK(maxLayout.fitsAttributeBudget());

    std::vector<InstanceProperty> nine = eight;
    nine.push_back(InstanceProperty{9, 16, 16, 9});
    const InstancePropertyLayout textureLayout(nine);
    CHECK(textureLayout.valid());
    CHECK(textureLayout.byteSize() == 144);
    CHECK(textureLayout.vec4Count() == 9);
    CHECK_FALSE(textureLayout.fitsAttributeBudget());

    CHECK(InstancePropertyLayout::kMaxTextureVec4 == 1'048'576u);
    std::vector<InstanceProperty> expandedTextureProperties;
    for (std::uint32_t i = 0; i < 3; ++i) {
        expandedTextureProperties.push_back(InstanceProperty{i + 1, 65'520, 65'520, i + 1});
    }
    const InstancePropertyLayout expandedTexture(expandedTextureProperties);
    CHECK(expandedTexture.valid());
    CHECK(expandedTexture.byteSize() == 196'560u);
    CHECK(expandedTexture.vec4Count() == 12'285u);
    CHECK(expandedTexture.properties()[2].byteOffset == 131'040u);
    CHECK_FALSE(expandedTexture.fitsAttributeBudget());

    std::vector<InstanceProperty> tooManyTextureProperties;
    for (std::uint32_t i = 0; i < 257; ++i) {
        tooManyTextureProperties.push_back(InstanceProperty{i + 1, 65'520, 65'520, i + 1});
    }
    const InstancePropertyLayout tooManyTexture(tooManyTextureProperties);
    CHECK_FALSE(tooManyTexture.valid());
    CHECK(tooManyTexture.properties().empty());
    CHECK(tooManyTexture.layoutId() == 0);

    const InstancePropertyLayout largeProperty(
        std::vector<InstanceProperty>{InstanceProperty{1, 132, 132, 1}});
    CHECK(largeProperty.valid());
    CHECK_FALSE(largeProperty.fitsAttributeBudget());

    const InstancePropertyLayout maxSingleProperty(
        std::vector<InstanceProperty>{InstanceProperty{1, 65'520, 65'520, 1}});
    CHECK(maxSingleProperty.valid());
    CHECK(maxSingleProperty.byteSize() == 65'520u);
    CHECK_FALSE(maxSingleProperty.fitsAttributeBudget());

    const InstancePropertyLayout wholeByteProperty(
        std::vector<InstanceProperty>{InstanceProperty{1, 65'535, 65'535, 1}});
    CHECK(wholeByteProperty.valid());
    CHECK(wholeByteProperty.byteSize() == 65'535u);
    CHECK_FALSE(wholeByteProperty.fitsAttributeBudget());

    const InstancePropertyLayout zeroSize(
        std::vector<InstanceProperty>{InstanceProperty{1, 0, 4, 1}});
    CHECK_FALSE(zeroSize.valid());

    const InstancePropertyLayout empty;
    CHECK(empty.valid());
    CHECK(empty.byteSize() == 0);
    CHECK(empty.vec4Count() == 0);
    CHECK(empty.layoutId() == 0);
    CHECK(empty.fitsAttributeBudget());
}
