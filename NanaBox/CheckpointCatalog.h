#pragma once

#include <Mile.Json.h>
#include <winrt/base.h>
#include <string>
#include <vector>

namespace NanaBox
{
    struct CheckpointCatalogSnapshot
    {
        nlohmann::json Value;
        std::string Content;
        bool Exists = false;
    };

    // Machine-protected metadata is separate from bulk VHD/VMRS storage.
    // A writable guest share must never become an authority for host restore
    // configuration or for deciding which host files a merge may change.
    class CheckpointCatalogStore
    {
    public:
        explicit CheckpointCatalogStore(std::wstring const& ConfigurationPath);
        CheckpointCatalogSnapshot Read() const;
        CheckpointCatalogSnapshot Commit(CheckpointCatalogSnapshot const& Expected,
            nlohmann::json Next) const;
        // A durable intent must precede disk/configuration mutation. Only one
        // operation owns this VM's checkpoint storage at a time.
        CheckpointCatalogSnapshot ReadOperation() const;
        CheckpointCatalogSnapshot BeginOperation(CheckpointCatalogSnapshot const& Catalog,
            std::string const& Kind, nlohmann::json Payload) const;
        CheckpointCatalogSnapshot AdvanceOperation(CheckpointCatalogSnapshot const& Expected,
            std::string const& Phase, nlohmann::json Payload) const;
        CheckpointCatalogSnapshot PublishOperation(CheckpointCatalogSnapshot const& Catalog,
            CheckpointCatalogSnapshot const& Operation, nlohmann::json Next) const;
        // Retain the journal on every failure, including insufficient space.
        // Completion is allowed only after this exact operation was published.
        void CompleteOperation(CheckpointCatalogSnapshot const& Expected) const;
        std::wstring const& Directory() const noexcept { return m_Directory; }

    private:
        CheckpointCatalogSnapshot ReadLocked() const;
        void Validate(nlohmann::json const& Value) const;
        CheckpointCatalogSnapshot ReadOperationLocked() const;
        void ValidateOperation(nlohmann::json const& Value) const;
        std::wstring m_ConfigurationPath, m_Directory, m_File, m_MutexName, m_OperationFile;
        std::vector<winrt::handle> m_Directories;
    };
}
