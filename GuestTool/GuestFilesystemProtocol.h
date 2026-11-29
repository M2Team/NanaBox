// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace NanaBox::GuestFs
{
    // This protocol carries guest paths and guest handles only. The host must
    // never interpret peer-supplied strings as host paths, UNC targets, commands
    // or loader names. The transport is bound to one runtime VM identity.
    constexpr std::uint16_t Version = 1;
    constexpr std::size_t HeaderBytes = 32;
    constexpr std::uint32_t MaximumPayload = 1024 * 1024;
    constexpr std::uint32_t MaximumPathBytes = 32768;
    constexpr std::uint16_t MaximumComponents = 256;
    constexpr std::uint32_t MaximumDirectoryEntries = 4096;
    using Bytes = std::vector<std::uint8_t>;

    struct ProtocolError : std::runtime_error { using std::runtime_error::runtime_error; };
    enum class Operation : std::uint16_t
    {
        Hello = 1, Stat, Enumerate, Open, Read, Write, Flush, Close,
        CreateDirectory, Remove, Rename, SetAttributes
    };
    enum class MessageKind : std::uint32_t { Request = 0, Reply = 1, Error = 2 };
    struct Header
    {
        Operation Code = Operation::Hello;
        MessageKind Kind = MessageKind::Request;
        std::uint32_t Length = 0;
        std::uint64_t RequestId = 0;
        std::uint64_t HandleId = 0;
    };

    inline bool ValidUtf8(std::string_view Text)
    {
        for (std::size_t I = 0; I < Text.size();)
        {
            auto A = static_cast<unsigned char>(Text[I++]);
            if (A < 0x80) { if (!A) return false; continue; }
            unsigned Count; std::uint32_t Value, Minimum;
            if (A >= 0xC2 && A <= 0xDF) { Count = 1; Value = A & 0x1F; Minimum = 0x80; }
            else if (A >= 0xE0 && A <= 0xEF) { Count = 2; Value = A & 0x0F; Minimum = 0x800; }
            else if (A >= 0xF0 && A <= 0xF4) { Count = 3; Value = A & 7; Minimum = 0x10000; }
            else return false;
            if (Count > Text.size() - I) return false;
            while (Count--)
            {
                auto B = static_cast<unsigned char>(Text[I++]);
                if ((B & 0xC0) != 0x80) return false;
                Value = (Value << 6) | (B & 0x3F);
            }
            if (Value < Minimum || Value > 0x10FFFF || (Value >= 0xD800 && Value <= 0xDFFF)) return false;
        }
        return true;
    }

    class Encoder
    {
    public:
        Bytes Data;
        Encoder& Number(std::uint64_t Value, unsigned Width)
        {
            if (Width != 1 && Width != 2 && Width != 4 && Width != 8) throw ProtocolError("Invalid integer width");
            if (Width != 8 && Value >= (std::uint64_t(1) << (Width * 8))) throw ProtocolError("Integer does not fit");
            Reserve(Width);
            for (unsigned I = 0; I < Width; ++I) Data.push_back(static_cast<std::uint8_t>(Value >> (I * 8)));
            return *this;
        }
        Encoder& Raw(void const* Source, std::size_t Size)
        {
            Reserve(Size);
            if (Size)
            {
                if (!Source) throw ProtocolError("Missing bytes");
                auto First = static_cast<std::uint8_t const*>(Source);
                Data.insert(Data.end(), First, First + Size);
            }
            return *this;
        }
        Encoder& Text(std::string_view Value)
        {
            if (Value.size() > MaximumPathBytes || !ValidUtf8(Value)) throw ProtocolError("Invalid UTF-8 text");
            Number(Value.size(), 4); return Raw(Value.data(), Value.size());
        }
    private:
        void Reserve(std::size_t Size)
        {
            if (Size > MaximumPayload || Data.size() > MaximumPayload - Size) throw ProtocolError("Frame too large");
        }
    };

    class Decoder
    {
        std::uint8_t const* Data;
        std::size_t Size, Position = 0;
    public:
        Decoder(void const* Source, std::size_t Length) : Data(static_cast<std::uint8_t const*>(Source)), Size(Length)
        {
            if ((!Source && Length) || Length > MaximumPayload) throw ProtocolError("Invalid payload length");
        }
        std::size_t Remaining() const { return Size - Position; }
        std::uint64_t Number(unsigned Width)
        {
            if (Width != 1 && Width != 2 && Width != 4 && Width != 8) throw ProtocolError("Invalid integer width");
            Need(Width); std::uint64_t Value = 0;
            for (unsigned I = 0; I < Width; ++I) Value |= std::uint64_t(Data[Position++]) << (I * 8);
            return Value;
        }
        Bytes Raw(std::size_t Length)
        {
            Need(Length); Bytes Value;
            if (Length) Value.assign(Data + Position, Data + Position + Length);
            Position += Length; return Value;
        }
        std::string Text()
        {
            auto Length = static_cast<std::size_t>(Number(4));
            if (Length > MaximumPathBytes) throw ProtocolError("Text too large");
            Need(Length); std::string Value;
            if (Length) Value.assign(reinterpret_cast<char const*>(Data + Position), Length);
            if (!ValidUtf8(Value)) throw ProtocolError("Invalid UTF-8 text");
            Position += Length; return Value;
        }
        void End() const { if (Remaining()) throw ProtocolError("Unexpected trailing data"); }
    private:
        void Need(std::size_t Length) const { if (Length > Remaining()) throw ProtocolError("Truncated frame"); }
    };

    inline void ValidateHeader(Header const& Value)
    {
        auto Code = static_cast<std::uint16_t>(Value.Code);
        if (Code < 1 || Code > static_cast<std::uint16_t>(Operation::SetAttributes) ||
            static_cast<std::uint32_t>(Value.Kind) > 2 || Value.Length > MaximumPayload || !Value.RequestId)
            throw ProtocolError("Invalid filesystem frame header");
    }
    inline std::array<std::uint8_t, HeaderBytes> EncodeHeader(Header const& Value)
    {
        ValidateHeader(Value); Encoder Out;
        Out.Raw("NBFS", 4).Number(Version, 2).Number(static_cast<std::uint16_t>(Value.Code), 2)
            .Number(static_cast<std::uint32_t>(Value.Kind), 4).Number(Value.Length, 4)
            .Number(Value.RequestId, 8).Number(Value.HandleId, 8);
        std::array<std::uint8_t, HeaderBytes> Result{};
        for (std::size_t I = 0; I < HeaderBytes; ++I) Result[I] = Out.Data[I];
        return Result;
    }
    inline Header DecodeHeader(void const* Data, std::size_t Size)
    {
        if (Size != HeaderBytes) throw ProtocolError("Invalid header size");
        Decoder In(Data, Size);
        if (In.Number(4) != 0x5346424E || In.Number(2) != Version) throw ProtocolError("Unknown filesystem protocol");
        Header Result;
        Result.Code = static_cast<Operation>(In.Number(2));
        Result.Kind = static_cast<MessageKind>(In.Number(4));
        Result.Length = static_cast<std::uint32_t>(In.Number(4));
        Result.RequestId = In.Number(8); Result.HandleId = In.Number(8);
        In.End(); ValidateHeader(Result); return Result;
    }

    // Root is an empty component list. Components cannot be used to smuggle a
    // second path, drive, stream or parent traversal across the guest boundary.
    inline void ValidateComponent(std::string_view Value)
    {
        if (Value.empty() || Value == "." || Value == ".." || Value.size() > 1024 ||
            Value.find_first_of("/\\:") != std::string_view::npos || !ValidUtf8(Value))
            throw ProtocolError("Invalid guest path component");
    }
    inline void EncodePath(Encoder& Out, std::vector<std::string> const& Components)
    {
        if (Components.size() > MaximumComponents) throw ProtocolError("Guest path too deep");
        std::size_t Total = 0;
        for (auto const& Component : Components)
        {
            ValidateComponent(Component); Total += Component.size() + 1;
            if (Total > MaximumPathBytes) throw ProtocolError("Guest path too long");
        }
        Out.Number(Components.size(), 2);
        for (auto const& Component : Components) Out.Text(Component);
    }
    inline std::vector<std::string> DecodePath(Decoder& In)
    {
        auto Count = In.Number(2);
        if (Count > MaximumComponents) throw ProtocolError("Guest path too deep");
        std::vector<std::string> Result; std::size_t Total = 0;
        for (std::uint64_t I = 0; I < Count; ++I)
        {
            auto Component = In.Text(); ValidateComponent(Component);
            Total += Component.size() + 1;
            if (Total > MaximumPathBytes) throw ProtocolError("Guest path too long");
            Result.push_back(std::move(Component));
        }
        return Result;
    }
    inline void ValidateIoRange(std::uint64_t Offset, std::uint32_t Length)
    {
        constexpr auto MaximumOffset = static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)());
        if (Length > MaximumPayload - 16 || Offset > MaximumOffset || Length > MaximumOffset - Offset)
            throw ProtocolError("Invalid guest file I/O range");
    }
    inline void ValidateReply(Header const& Request, Header const& Reply)
    {
        ValidateHeader(Request); ValidateHeader(Reply);
        if (Request.Kind != MessageKind::Request || Reply.Kind == MessageKind::Request ||
            Reply.RequestId != Request.RequestId || Reply.Code != Request.Code ||
            // Open creates a new handle. No other operation may substitute one.
            (Request.Code != Operation::Open && Reply.HandleId != Request.HandleId))
            throw ProtocolError("Mismatched guest filesystem response");
    }
}
