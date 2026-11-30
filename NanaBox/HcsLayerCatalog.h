// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerRequest.h"
#include "HcsNamespaceIdentity.h"
#include <map>
#include <algorithm>

namespace NanaBox::HcsLayers
{
// Persistent operation state. The backend must publish Begin before invoking
// native storage APIs. An interrupted call is uncertain, never silently retried.
class Catalog
{
    using Json = nlohmann::json;
    Json Value;
    static std::string Id(Json const& value)
    {
        auto text = value.get<std::string>();
        if (CanonicalNativeCheckpointId(text) != text)
            throw winrt::hresult_invalid_argument();
        return text;
    }
    Json& Find(std::string const& id)
    {
        for (auto& layer : Value["Layers"])
            if (layer.at("Id") == id) return layer;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    void Advance(std::uint64_t expected)
    {
        auto revision = Unsigned(Value.at("Revision"));
        if (revision != expected)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if (revision == UINT64_MAX)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        Value["Revision"] = revision + 1;
    }
public:
    explicit Catalog(Json value = {{"Version", 1}, {"Revision", 0}, {"Layers", Json::array()}})
        : Value(std::move(value)) { Validate(Value); }
    static void Validate(Json const& value)
    {
        if (!value.is_object() || value.size() != 3 || value.at("Version") != 1 ||
            !value.at("Layers").is_array() || value.at("Layers").size() > 4096)
            throw winrt::hresult_invalid_argument(L"Unsupported HCS layer catalog.");
        (void)Unsigned(value.at("Revision"));
        std::map<std::string, std::size_t> order;
        std::size_t position = 0;
        for (auto const& layer : value.at("Layers"))
        {
            auto id = Id(layer.at("Id"));
            if (!order.emplace(id, position).second || layer.size() != 8)
                throw winrt::hresult_invalid_argument();
            auto kind = layer.at("Kind").get<std::string>();
            auto phase = layer.at("Phase").get<std::string>();
            if ((kind != "ReadOnly" && kind != "Writable" && kind != "LegacyWritable") ||
                (phase != "Pending" && phase != "Ready" && phase != "Uncertain" && phase != "Deleted"))
                throw winrt::hresult_invalid_argument();
            if (!layer.at("References").is_array() || layer.at("References").size() > 4096 ||
                !layer.at("Parents").is_array() || layer.at("Parents").size() > 128 ||
                !layer.at("Operation").is_string() || layer.at("Operation").get<std::string>().size() > 64)
                throw winrt::hresult_invalid_argument();
            if (!layer.at("OperationId").get<std::string>().empty()) (void)Id(layer.at("OperationId"));
            (void)Unsigned(layer.at("LastHResult"));
            std::set<std::string> parents, references;
            for (auto const& parent : layer.at("Parents"))
            {
                auto key = Id(parent);
                auto found = order.find(key);
                if (!parents.emplace(key).second || found == order.end() || found->second >= position)
                    throw winrt::hresult_invalid_argument(L"Invalid HCS layer dependency order.");
                if (value.at("Layers").at(found->second).at("Phase") == "Deleted" && phase != "Deleted")
                    throw winrt::hresult_invalid_argument(L"A live layer cannot depend on a deleted layer.");
            }
            for (auto const& reference : layer.at("References"))
                if (!references.emplace(Id(reference)).second) throw winrt::hresult_invalid_argument();
            ++position;
        }
    }
    Json const& Snapshot() const { return Value; }
    std::string Create(std::string const& kind, std::vector<std::string> const& parents,
                       std::string const& operation, std::uint64_t revision)
    {
        auto next = Value;
        try
        {
            Advance(revision);
            if (kind != "ReadOnly" && kind != "Writable" && kind != "LegacyWritable")
                throw winrt::hresult_invalid_argument();
            for (auto const& parent : parents)
                if (Find(parent).at("Phase") != "Ready" || Find(parent).at("Kind") != "ReadOnly")
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Antecedent layers must be ready and immutable.");
            auto id = HcsNamespaceIdentity::NewKernelId();
            Value["Layers"].push_back({{"Id", id}, {"Kind", kind}, {"Parents", parents},
                {"References", Json::array()}, {"Phase", "Pending"}, {"Operation", operation},
                {"OperationId", HcsNamespaceIdentity::NewKernelId()}, {"LastHResult", 0}});
            Validate(Value); return id;
        }
        catch (...) { Value = std::move(next); throw; }
    }
    std::string Begin(std::string const& id, std::string const& operation, std::uint64_t revision)
    {
        auto& layer = Find(id);
        if (layer.at("Phase") != "Ready" || !layer.at("References").empty())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"The layer is busy or requires recovery.");
        for (auto const& child : Value.at("Layers"))
            if (child.at("Phase") != "Deleted")
                for (auto const& parent : child.at("Parents"))
                    if (parent == id) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"A child layer retains this layer.");
        if (operation.empty() || operation.size() > 64) throw winrt::hresult_invalid_argument();
        Advance(revision);
        auto nonce = HcsNamespaceIdentity::NewKernelId();
        layer["Phase"] = "Pending"; layer["Operation"] = operation; layer["OperationId"] = nonce;
        return nonce;
    }
    // A failed HRESULT is conservatively uncertain: native calls may have
    // changed disk state before failing. No automatic delete/retry is implied.
    void Complete(std::string const& id, std::string const& operationId, HRESULT result,
                  bool deletionConfirmed, std::uint64_t revision)
    {
        auto& layer = Find(id);
        if (layer.at("Phase") != "Pending" || layer.at("OperationId") != operationId)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if (deletionConfirmed && (FAILED(result) || layer.at("Operation") != "Destroy"))
            throw winrt::hresult_invalid_argument();
        Advance(revision);
        layer["LastHResult"] = static_cast<std::uint32_t>(result);
        layer["Phase"] = FAILED(result) || (layer.at("Operation") == "Destroy" && !deletionConfirmed) ? "Uncertain" : deletionConfirmed ? "Deleted" : "Ready";
    }
    void Reference(std::string const& id, std::string const& consumer, bool acquire, std::uint64_t revision)
    {
        (void)Id(consumer);
        auto& layer = Find(id);
        if (layer.at("Phase") != "Ready") throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        auto& refs = layer["References"];
        auto found = std::find(refs.begin(), refs.end(), Json(consumer));
        if (acquire && found != refs.end()) return;
        if (!acquire && found == refs.end()) return;
        Advance(revision);
        if (acquire) refs.push_back(consumer); else refs.erase(found);
    }
};
} // namespace NanaBox::HcsLayers
