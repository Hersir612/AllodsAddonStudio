#pragma once

#include "io/client_database.h"

namespace aoui::io::client {

// Shared by layout detection and conversion into editor coordinates.
inline constexpr float kCoordinateLimit = 100'000.0F;

// The 64-bit reference layout provides relative positions within a group.
// Absolute positions and array strides are resolved from each database.
struct ClientUiProfile {
    Offset sectionBinds = 40, sectionName = 104;
    Offset bindStride = 104, bindKeys = 8, bindNameIndex = 64, bindSysName = 72;
    Offset stringStride = 24;
    Offset addonForm = 40, addonName = 48, addonRelatedWidgets = 512;
    Offset addonRelatedTextures = 248;
    Offset addonRelatedTexts = 216, relatedTextStride = 64, relatedTextIndex = 56;
    Offset backLayer = 40, children = 48, name = 88;
    Offset placeX = 120, placeY = 152, sizingWidgets = 192;
    Offset priority = 232, fade = 272, pickMask = 280, pointing = 288;
    Offset textureMask = 376, enabled = 384, visible = 388;
    Offset align = 0, highPos = 4, maximum = 8, minimum = 12, pos = 16, size = 20, sizing = 24;
    Offset layerColor = 40, simpleItem = 56, simpleScaling = 72, tiledEdges = 56, tiledItem = 88;
    Offset textureItemTexture = 40, texturePak = 64, textureEntry = 72;
    Offset textureHeight = 120, textureRealHeight = 136, textureRealWidth = 140,
           textureFormat = 144, textureWidth = 148;
    Offset buttonVariants = 448, buttonVariantBytes = 416;
    Offset buttonHighlightLayer = 8, buttonDisabledLayer = 112, buttonHighlightedLayer = 160,
           buttonNormalLayer = 208, buttonPushedLayer = 256, buttonPushedHighlightedLayer = 304;
    Offset buttonStateFormatBeforeLayer = 8, buttonText = 336;
    Offset containerBorder = 400, scrollBar = 424;
    Offset editCursor1 = 400, editCursor2 = 408, editCursorWidth = 420, editCursorBlinkMs = 416;
    Offset sliderButton = 424, discreteSliderSteps = 436;
    Offset mapName = 240, mapTexture = 264;
    Offset relatedRecords = 40, relatedStride = 40, relatedName = 8, relatedTarget = 32;
    Offset frontLayer = 80, elementsInterval = 412, arrangement = 432;
    Offset buttonTag = 424, reaction = 24, rightClick = 48, reactionOnUp = 408;
    Offset textFormat = 448, textValues = 480, valueStride = 64, valueTag = 8, valueIndex = 56;
    Offset delay = 52, atlases = 56, atlasStride = 48, atlasItem = 40, frames = 8;
    Offset frameStride = 28, frameX = 12, frameY = 16, frameWidth = 20, frameHeight = 24;
    Offset layoutX = 80, layoutY = 84;
    Offset localizedObjects = 40, childStride = 8, childPointer = 0, keyName = 0;
    Offset sizingStride = 8, sizingPointer = 0;
    Offset groupStride = 40, groupName = 8, groupTarget = 32;
    Offset textRecords = 40, textName = 8, textureRecords = 40;
    Offset textureStride = 40, textureName = 8, textureTarget = 32;
};

[[nodiscard]] std::expected<ClientUiProfile, QString>
resolveProfile(const ClientDatabase& db, const ClientDatabase* language, Offset textCount,
               const fs::path& cache, const QString& stamp);

} // namespace aoui::io::client
