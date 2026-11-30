#include "../GuestTool/GuestLinuxRandom.h"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
    unsigned FstatCalls = 0;
    unsigned FstatInterrupts = 0;
    dev_t FstatDevice = 0;
}

extern "C" int __real_fstat(int, struct stat*);
extern "C" int __wrap_fstat(int File, struct stat* Value)
{
    if (File != 123) return __real_fstat(File, Value);
    ++FstatCalls;
    if (FstatInterrupts) { --FstatInterrupts; errno = EINTR; return -1; }
    *Value = {};
    Value->st_uid = 0;
    Value->st_mode = S_IFCHR | 0666;
    Value->st_rdev = FstatDevice;
    return 0;
}

namespace
{
    struct Action { ssize_t Result; int Error = 0; unsigned char Value = 0; };
    struct FakeCalls
    {
        static inline std::vector<Action> Gets, Reads;
        static inline std::vector<std::pair<int, int>> Opens;
        static inline std::size_t GetIndex = 0, ReadIndex = 0, OpenIndex = 0;
        static inline unsigned VerifyCalls = 0, CloseCalls = 0;
        static inline bool VerifyResult = true;
        static void Reset()
        {
            Gets.clear(); Reads.clear(); Opens.clear(); GetIndex = ReadIndex = OpenIndex = 0;
            VerifyCalls = CloseCalls = 0; VerifyResult = true;
        }
        static ssize_t Get(void* Output, std::size_t Requested)
        {
            if (GetIndex >= Gets.size()) throw std::runtime_error("unexpected getrandom call");
            auto Item = Gets[GetIndex++]; errno = Item.Error;
            if (Item.Result > 0 && static_cast<std::size_t>(Item.Result) <= Requested)
                std::memset(Output, Item.Value, static_cast<std::size_t>(Item.Result));
            return Item.Result;
        }
        static int Open()
        {
            if (OpenIndex >= Opens.size()) throw std::runtime_error("unexpected fallback open");
            auto Item = Opens[OpenIndex++]; errno = Item.second; return Item.first;
        }
        static bool Verify(int)
        { ++VerifyCalls; return VerifyResult; }
        static ssize_t Read(int, void* Output, std::size_t Requested)
        {
            if (ReadIndex >= Reads.size()) throw std::runtime_error("unexpected fallback read");
            auto Item = Reads[ReadIndex++]; errno = Item.Error;
            if (Item.Result > 0 && static_cast<std::size_t>(Item.Result) <= Requested)
                std::memset(Output, Item.Value, static_cast<std::size_t>(Item.Result));
            return Item.Result;
        }
        static void Close(int) { ++CloseCalls; }
    };
    struct FakeCallsWithSystemVerify
    {
        static ssize_t Get(void* Output, std::size_t Requested) { return FakeCalls::Get(Output, Requested); }
        static int Open() { return FakeCalls::Open(); }
        static bool Verify(int File) { return NanaBox::GuestLinux::Random::System::Verify(File); }
        static ssize_t Read(int File, void* Output, std::size_t Requested)
        { return FakeCalls::Read(File, Output, Requested); }
        static void Close(int File) { FakeCalls::Close(File); }
    };
    int Checks = 0, Failures = 0;
    void Check(bool Condition, char const* Label)
    {
        ++Checks;
        if (Condition) return;
        ++Failures; std::cerr << "FAIL: " << Label << '\n';
    }
    template<class ActionFn> bool Rejects(ActionFn&& Value)
    { try { Value(); } catch (...) { return true; } return false; }

    void TestDirectKernelPath()
    {
        FakeCalls::Reset();
        FakeCalls::Gets = {{-1, EINTR}, {2, 0, 0x21}, {4, 0, 0x42}};
        unsigned char Output[6]{};
        NanaBox::GuestLinux::Random::FillUsing<FakeCalls>(Output, sizeof(Output));
        Check(std::vector<unsigned char>(Output, Output + sizeof(Output)) ==
            std::vector<unsigned char>{0x21, 0x21, 0x42, 0x42, 0x42, 0x42},
            "getrandom retries EINTR and completes short reads");
        Check(FakeCalls::GetIndex == 3 && FakeCalls::OpenIndex == 0 && FakeCalls::ReadIndex == 0 &&
            FakeCalls::VerifyCalls == 0 && FakeCalls::CloseCalls == 0,
            "successful kernel path never opens fallback device");

        FakeCalls::Reset();
        NanaBox::GuestLinux::Random::FillUsing<FakeCalls>(nullptr, 0);
        Check(FakeCalls::GetIndex == 0 && FakeCalls::OpenIndex == 0,
            "zero-byte request succeeds without a syscall");
        Check(Rejects([] { NanaBox::GuestLinux::Random::FillUsing<FakeCalls>(nullptr, 1); }) &&
            FakeCalls::GetIndex == 0, "nonzero request rejects null output before syscall");
    }

    void TestFallbackOnlyOnEnosys()
    {
        FakeCalls::Reset();
        FakeCalls::Gets = {{-1, ENOSYS}};
        FakeCalls::Opens = {{-1, EINTR}, {7, 0}};
        FakeCalls::Reads = {{-1, EINTR}, {2, 0, 0x33}, {2, 0, 0x44}};
        unsigned char Output[4]{};
        NanaBox::GuestLinux::Random::FillUsing<FakeCalls>(Output, sizeof(Output));
        Check(std::vector<unsigned char>(Output, Output + sizeof(Output)) ==
            std::vector<unsigned char>{0x33, 0x33, 0x44, 0x44},
            "ENOSYS fallback retries open/read EINTR and completes short reads");
        Check(FakeCalls::OpenIndex == 2 && FakeCalls::VerifyCalls == 1 && FakeCalls::ReadIndex == 3 &&
            FakeCalls::CloseCalls == 1, "fallback verifies and closes the opened device exactly once");

        for (int Error : {EPERM, EAGAIN, EIO})
        {
            FakeCalls::Reset(); FakeCalls::Gets = {{-1, Error}};
            Check(Rejects([] { unsigned char Data[1]{}; NanaBox::GuestLinux::Random::FillUsing<FakeCalls>(Data, sizeof(Data)); }) &&
                FakeCalls::OpenIndex == 0,
                "only ENOSYS selects fallback; other kernel errors fail closed");
        }
    }

    void TestInvalidLengthsAndFallbackCleanup()
    {
        FakeCalls::Reset(); FakeCalls::Gets = {{0, 0}};
        Check(Rejects([] { unsigned char Data[1]{}; NanaBox::GuestLinux::Random::FillUsing<FakeCalls>(Data, sizeof(Data)); }) &&
            FakeCalls::OpenIndex == 0, "zero-length kernel response is rejected without fallback");

        FakeCalls::Reset(); FakeCalls::Gets = {{2, 0, 0x11}};
        Check(Rejects([] { unsigned char Data[1]{}; NanaBox::GuestLinux::Random::FillUsing<FakeCalls>(Data, sizeof(Data)); }) &&
            FakeCalls::OpenIndex == 0, "oversized kernel response is rejected without fallback");

        FakeCalls::Reset(); FakeCalls::Gets = {{-1, ENOSYS}}; FakeCalls::Opens = {{9, 0}};
        FakeCalls::VerifyResult = false;
        Check(Rejects([] { unsigned char Data[1]{}; NanaBox::GuestLinux::Random::FillUsing<FakeCalls>(Data, sizeof(Data)); }) &&
            FakeCalls::VerifyCalls == 1 && FakeCalls::ReadIndex == 0 && FakeCalls::CloseCalls == 1,
            "untrusted fallback device is rejected and closed before reading");

        FakeCalls::Reset(); FakeCalls::Gets = {{-1, ENOSYS}}; FakeCalls::Opens = {{-1, EACCES}};
        Check(Rejects([] { unsigned char Data[1]{}; NanaBox::GuestLinux::Random::FillUsing<FakeCalls>(Data, sizeof(Data)); }) &&
            FakeCalls::VerifyCalls == 0 && FakeCalls::CloseCalls == 0,
            "fallback open failure is returned without verification or spurious close");

        FakeCalls::Reset(); FakeCalls::Gets = {{-1, ENOSYS}}; FakeCalls::Opens = {{10, 0}};
        FakeCalls::Reads = {{0, 0}};
        Check(Rejects([] { unsigned char Data[1]{}; NanaBox::GuestLinux::Random::FillUsing<FakeCalls>(Data, sizeof(Data)); }) &&
            FakeCalls::CloseCalls == 1, "fallback EOF fails and still closes its device");

        FakeCalls::Reset(); FakeCalls::Gets = {{-1, ENOSYS}}; FakeCalls::Opens = {{11, 0}};
        FakeCalls::Reads = {{-1, EIO}};
        Check(Rejects([] { unsigned char Data[1]{}; NanaBox::GuestLinux::Random::FillUsing<FakeCalls>(Data, sizeof(Data)); }) &&
            FakeCalls::CloseCalls == 1, "fallback read failure fails and still closes its device");
    }

    void TestSystemDeviceVerificationRetriesFstat()
    {
        FakeCalls::Reset(); FakeCalls::Gets = {{-1, ENOSYS}}; FakeCalls::Opens = {{123, 0}};
        FakeCalls::Reads = {{1, 0, 0x55}}; FstatCalls = 0; FstatInterrupts = 1; FstatDevice = makedev(1, 9);
        unsigned char Output[1]{};
        NanaBox::GuestLinux::Random::FillUsing<FakeCallsWithSystemVerify>(Output, sizeof(Output));
        Check(Output[0] == 0x55 && FstatCalls == 2 && FakeCalls::CloseCalls == 1,
            "fstat retries EINTR and accepts only root-owned character device 1:9");

        FakeCalls::Reset(); FakeCalls::Gets = {{-1, ENOSYS}}; FakeCalls::Opens = {{123, 0}};
        FstatCalls = 0; FstatInterrupts = 0; FstatDevice = makedev(1, 8);
        Check(Rejects([] { unsigned char Data[1]{}; NanaBox::GuestLinux::Random::FillUsing<FakeCallsWithSystemVerify>(Data, sizeof(Data)); }) &&
            FstatCalls == 1 && FakeCalls::ReadIndex == 0 && FakeCalls::CloseCalls == 1,
            "fallback rejects a device with the wrong major/minor before reading and closes it");
    }
}

int main()
{
    TestDirectKernelPath();
    TestFallbackOnlyOnEnosys();
    TestInvalidLengthsAndFallbackCleanup();
    TestSystemDeviceVerificationRetriesFstat();
    std::cout << "Guest Linux random tests: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
