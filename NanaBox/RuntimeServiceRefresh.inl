// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Included inside RuntimeService.cpp's private implementation namespace.
Json RefreshRuntimeServiceConfiguration(Catalog const& store, Json const& request)
{
    for (auto const& [key, value] : request.items())
        if (key != "Action" && key != "Id" && key != "Root" && key != "ServiceName")
            throw winrt::hresult_invalid_argument();
    auto registration = OpenService(store, SERVICE_QUERY_CONFIG);
    auto id = NanaBox::CanonicalNativeCheckpointId(request.at("Id").get<std::string>());
    Json selected;
    store.Edit([&](Json& data)
    {
        for (auto const& entry : data.at("Machines")) if (entry.at("Id") == id) selected = entry;
    }, false);
    if (selected.is_null()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    auto stopped = [](Json const& entry)
    {
        if (entry.value("Phase", std::string()) != "Stopped" || entry.value("ProcessId", 0UL) ||
            !entry.value("PendingAction", std::string()).empty())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),
                L"Stop this registered virtual machine and finish pending operations before refreshing its configuration.");
    };
    stopped(selected);
    auto snapshot = store.Root / (std::wstring(winrt::to_hstring(id)) + L".7b");
    if (::_wcsicmp(snapshot.c_str(), winrt::to_hstring(selected.at("SnapshotPath").get<std::string>()).c_str()))
        throw winrt::hresult_access_denied();
    std::string previous;
    {
        auto pin = RequireProtectedStorage(snapshot);
        previous = NanaBox::RuntimeStorage::ReadProtectedText(snapshot, 16 * 1024 * 1024);
    }
    auto registered = NanaBox::DeserializeConfiguration(previous);
    auto source = ::GetAbsolutePath(winrt::to_hstring(selected.at("SourcePath").get<std::string>()).c_str());
    auto content = ::ReadAllTextFromUtf8TextFile(source);
    auto configuration = NanaBox::DeserializeConfiguration(content);
    if (registered.HcsIdentity.KernelName(registered.Name) != configuration.HcsIdentity.KernelName(configuration.Name) ||
        !NanaBox::SameHcsNamespaceIdentity(registered.HcsIdentity, configuration.HcsIdentity))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"Refreshing a configuration cannot change its persistent HCS identity.");
    // VM ownership always precedes the artifact publication lock. A stopped
    // catalog row alone is not sufficient proof that no other frontend owns it.
    NanaBox::HcsStoppedOwnership ownership(configuration);
    NanaBox::CheckpointArtifactStore::Guard publication;
    auto working = Fs::path(source).parent_path().wstring();
    NanaBox::CheckpointArtifactRegistry artifacts;
    artifacts.EnrollConfiguration(source, working);
    NanaBox::RegisterCheckpointConfigurationImports(artifacts, source, configuration, working);
    NanaBox::RegisterCheckpointConfigurationExposures(artifacts, configuration, working);
    auto lease = artifacts.AcquireReferences(source, NanaBox::ExistingCheckpointConfigurationReferences(configuration, working), "Creation");
    auto release = Mile::ScopeExitTaskHandler([&]() { try { artifacts.ReleaseStoppedReferences(lease); } catch (...) {} });
    bool found = false;
    store.Edit([&](Json& data)
    {
        for (auto& entry : data.at("Machines")) if (entry.at("Id") == id)
        {
            if (entry != selected) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            stopped(entry);
            // The normal writer verifies the exact previous bytes and retains
            // the mandatory BOM. Never replace the catalog or its approvals.
            ::WriteAllTextToUtf8TextFile(snapshot.wstring(), content.substr(3), &previous);
            Protect(snapshot);
            artifacts.EnrollConfiguration(snapshot.wstring(), working);
            entry["Name"] = configuration.Name;
            entry["WorkingDirectory"] = winrt::to_string(working);
            entry["LastError"] = "";
            found = true; break;
        }
    }, false);
    if (!found) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    return {{"Success", true}, {"Id", id}, {"ConfigurationRefreshed", true}, {"State", "Stopped"}};
}
