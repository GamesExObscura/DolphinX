// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <vector>

#include <gtest/gtest.h>

#include "Common/CommonTypes.h"
#include "Common/Swap.h"
#include "VideoCommon/CPMemory.h"
#include "VideoCommon/OpcodeDecoding.h"

namespace
{
class RecordingCallback final : public OpcodeDecoder::Callback
{
public:
  void OnXF(u16 address, u8 count, const u8* data) override
  {
    xf_address = address;
    ++xf_calls;
    for (u8 i = 0; i < count; ++i)
      xf_values.push_back(Common::swap32(data + i * sizeof(u32)));
  }
  void OnBP(u8 command, u32 value) override
  {
    bp_command = command;
    bp_value = value;
    ++bp_calls;
  }
  void OnCP(u8, u32) override { ADD_FAILURE() << "Unexpected CP command"; }
  void OnIndexedLoad(CPArray, u32, u16, u8) override { ADD_FAILURE() << "Unexpected indexed load"; }
  void OnPrimitiveCommand(OpcodeDecoder::Primitive, u8, u32, u16, const u8*) override
  {
    ADD_FAILURE() << "Unexpected primitive command";
  }
  void OnDisplayList(u32, u32) override { ADD_FAILURE() << "Unexpected display list"; }
  void OnNop(u32 count) override { nop_count += count; }
  void OnUnknown(u8, const u8*) override { ADD_FAILURE() << "Unexpected opcode"; }
  void OnCommand(const u8*, u32 size) override { command_sizes.push_back(size); }
  CPState& GetCPState() override { return cp_state; }
  u32 GetVertexSize(u8) override { return 0; }

  CPState cp_state{};
  u16 xf_address = 0;
  u32 xf_calls = 0;
  std::vector<u32> xf_values;
  u8 bp_command = 0;
  u32 bp_value = 0;
  u32 bp_calls = 0;
  u32 nop_count = 0;
  std::vector<u32> command_sizes;
};

void AppendWord(std::vector<u8>& data, u32 value)
{
  data.push_back(static_cast<u8>(value >> 24));
  data.push_back(static_cast<u8>(value >> 16));
  data.push_back(static_cast<u8>(value >> 8));
  data.push_back(static_cast<u8>(value));
}

std::vector<u8> MakeXFCommand(u32 count, u32 unused_bits)
{
  std::vector<u8> data{0x10};
  AppendWord(data, unused_bits | ((count - 1) << 16) | 0x0844);
  for (u32 i = 0; i < count; ++i)
    AppendWord(data, 0x12345600 + i);
  return data;
}
}  // namespace

TEST(OpcodeDecoderTest, XFUnusedHeaderBitsDoNotInterruptTheCommandStream)
{
  // NCAA College Football 2K3 emits header 0x06000844. The unused upper bits must not
  // trigger a panic or turn this one-register write into a longer transfer.
  const std::array<u8, 14> data{0x10, 0x06, 0x00, 0x08, 0x44, 0x12, 0x34,
                                0x56, 0x78, 0x61, 0x45, 0x00, 0x00, 0x02};
  RecordingCallback callback;
  EXPECT_EQ(OpcodeDecoder::Run(data.data(), static_cast<u32>(data.size()), callback), data.size());
  EXPECT_EQ(callback.xf_calls, 1u);
  EXPECT_EQ(callback.xf_address, 0x0844);
  EXPECT_EQ(callback.xf_values, std::vector<u32>{0x12345678});
  EXPECT_EQ(callback.bp_calls, 1u);
  EXPECT_EQ(callback.bp_command, 0x45);
  EXPECT_EQ(callback.bp_value, 2u);
  EXPECT_EQ(callback.command_sizes, (std::vector<u32>{9, 5}));
}

TEST(OpcodeDecoderTest, XFTransferCountsAndFollowingCommands)
{
  for (u32 count = 1; count <= 16; ++count)
  {
    for (u32 unused_bits : {0u, 0x00100000u, 0x06000000u, 0xfff00000u})
    {
      SCOPED_TRACE(::testing::Message() << "count=" << count << " unused=" << unused_bits);
      auto data = MakeXFCommand(count, unused_bits);
      data.insert(data.end(), {0, 0, 0});
      RecordingCallback callback;
      EXPECT_EQ(OpcodeDecoder::Run(data.data(), static_cast<u32>(data.size()), callback),
                data.size());
      EXPECT_EQ(callback.xf_calls, 1u);
      EXPECT_EQ(callback.xf_address, 0x0844);
      ASSERT_EQ(callback.xf_values.size(), count);
      for (u32 i = 0; i < count; ++i)
        EXPECT_EQ(callback.xf_values[i], 0x12345600 + i);
      EXPECT_EQ(callback.nop_count, 3u);
      EXPECT_EQ(callback.command_sizes, (std::vector<u32>{5 + 4 * count, 3}));
    }
  }
}

TEST(OpcodeDecoderTest, XFIncompleteTransfersHaveNoSideEffects)
{
  const auto data = MakeXFCommand(16, 0xfff00000);
  for (u32 available = 0; available < data.size(); ++available)
  {
    SCOPED_TRACE(available);
    RecordingCallback callback;
    EXPECT_EQ(OpcodeDecoder::RunCommand(data.data(), available, callback), 0u);
    EXPECT_EQ(callback.xf_calls, 0u);
    EXPECT_TRUE(callback.xf_values.empty());
    EXPECT_TRUE(callback.command_sizes.empty());
  }
}
