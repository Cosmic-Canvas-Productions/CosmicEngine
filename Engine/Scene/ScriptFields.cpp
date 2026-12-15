#include "Document.hpp"
#include <Core/Utf8.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace cosmic::scene {
namespace {
auto key(const ScriptField& field) noexcept { return std::pair{field.script,field.id}; }

bool valid(bool) { return true; }
bool valid(int32_t) { return true; }
bool valid(float n) { return std::isfinite(n); }
bool valid(const glm::vec3& v) { return valid(v.x) && valid(v.y) && valid(v.z); }
bool valid(ObjectReference) { return true; }
bool valid(const std::string& value) {
    return value.size() <= ScriptFields::maxTextBytes && validUtf8(value);
}
} // namespace

ScriptFields::ScriptFields(std::vector<ScriptField> fields) {
    if (fields.empty()) return;
    if (fields.size() > maxPerObject) throw std::invalid_argument("Too many script fields on an object");
    std::ranges::sort(fields,{},key);
    size_t group{};
    for (size_t i = 0; i < fields.size(); ++i) {
        const auto& field = fields[i];
        if (!field.script || !field.id) throw std::invalid_argument("Zero script or field ID");
        if (i && key(fields[i-1]) == key(field))
            throw std::invalid_argument("Duplicate script field ID " + std::to_string(field.id) +
                                        " for script " + std::to_string(field.script));
        if (field.script != fields[group].script) group = i;
        if (i-group >= maxPerScript) throw std::invalid_argument("Too many fields on a script");
        if (!std::visit([](const auto& value) { return valid(value); },field.value))
            throw std::invalid_argument("Invalid script field value");
    }
    block = std::make_shared<const std::vector<ScriptField>>(std::move(fields));
}

std::span<const ScriptField> ScriptFields::forScript(AssetId script) const noexcept {
    if (!block) return {};
    return std::ranges::equal_range(*block,script,{},&ScriptField::script);
}

bool ScriptFields::operator==(const ScriptFields& other) const {
    return block == other.block || std::ranges::equal(all(),other.all());
}

size_t ScriptFields::storageBytes() const noexcept {
    if (!block) return 0;
    size_t bytes = sizeof(*block)+block->capacity()*sizeof(ScriptField);
    for (const auto& field : *block)
        if (const auto* text = std::get_if<std::string>(&field.value)) bytes += text->capacity()+1;
    return bytes;
}

void ScriptFields::validateAttachments(std::span<const AssetId> scripts) const {
    AssetId previous{};
    for (const auto& field : all()) {
        if (field.script != previous && !std::ranges::contains(scripts,field.script))
            throw std::invalid_argument("A script field refers to a detached script");
        previous = field.script;
    }
}

void ScriptFields::validateReferences(const TransformGraph& graph) const {
    for (const auto& field : all()) {
        const auto* ref = std::get_if<ObjectReference>(&field.value);
        if (ref && ref->id && !graph.find(ref->id)) throw std::invalid_argument("Missing script object reference");
    }
}
} // namespace cosmic::scene

