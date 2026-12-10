// Copyright 2026 MozoLM Authors.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "mozolm/grpc/server_async_impl.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "gmock/gmock.h"
#include "nisaba/port/status-matchers.h"
#include "protobuf-matchers/protocol-buffer-matchers.h"
#include "gtest/gtest.h"
#include "absl/status/status.h"
#include "include/grpcpp/grpcpp.h"
#include "include/grpcpp/server_context.h"
#include "mozolm/grpc/service.grpc.pb.h"
#include "mozolm/models/language_model.h"
#include "mozolm/models/model_config.pb.h"
#include "mozolm/models/model_factory.h"
#include "mozolm/models/model_storage.pb.h"
#include "mozolm/models/ppm_as_fst_options.pb.h"
#include "nisaba/port/file_util.h"
#include "nisaba/port/utf8_util.h"

namespace mozolm {
namespace grpc {
namespace {

constexpr float kFloatDelta = 0.00001;  // Delta for float comparisons.

using ::grpc::Status;
using ::grpc::ServerContext;

class ServerAsyncImplMock : public ServerAsyncImpl {
 public:
  ServerAsyncImplMock()
      : ServerAsyncImpl(models::MakeModelHub(ModelHubConfig()).value()) {}
  explicit ServerAsyncImplMock(const ModelHubConfig& config)
      : ServerAsyncImpl(models::MakeModelHub(config).value()) {}
};

// Check that a call to GetLMScores returns the expected status error code.
void CheckGetLMScoresError(int64_t state, ::grpc::StatusCode error_code) {
  ServerAsyncImplMock server;
  ServerContext context;
  GetContextRequest request;
  LMScores response;
  request.set_state(state);
  const GetContextRequest* request_ptr(&request);
  Status status = server.HandleRequest(&context, request_ptr, &response);
  ASSERT_EQ(status.error_code(), error_code);
}

// Check that a call to GetLMScores succeeds and returns the expected
// probabilities and normalization.
void CheckGetLMScores(int64_t state, const std::string& context_str = "") {
  ServerAsyncImplMock server;
  ServerContext context;
  GetContextRequest request;
  LMScores response;
  request.set_state(state);
  request.set_context(context_str);
  const GetContextRequest* request_ptr(&request);
  Status status = server.HandleRequest(&context, request_ptr, &response);
  ASSERT_TRUE(status.ok());
  ASSERT_EQ(response.probabilities_size(), 28);
  ASSERT_NEAR(response.normalization(), 28.0, kFloatDelta);
  double uniform_value = static_cast<double>(1.0) / static_cast<double>(28);
  for (int i = 0; i < 28; i++) {
    ASSERT_NEAR(response.probabilities(i), uniform_value, kFloatDelta);
  }
}

// Check that a call to GetNextState succeeds and returns the expected state.
void CheckGetNextState(int64_t state, const std::string& context_str,
                       int64_t expected_state) {
  ServerAsyncImplMock server;
  ServerContext context;
  GetContextRequest request;
  NextState response;
  request.set_state(state);
  request.set_context(context_str);
  Status status = server.HandleRequest(&context, &request, &response);
  ASSERT_TRUE(status.ok());
  EXPECT_EQ(response.next_state(), expected_state);
}

// Check that a call to GetNextState returns the expected status error code.
void CheckGetNextStateError(int64_t state, ::grpc::StatusCode error_code) {
  ServerAsyncImplMock server;
  ServerContext context;
  GetContextRequest request;
  NextState response;
  request.set_state(state);
  Status status = server.HandleRequest(&context, &request, &response);
  ASSERT_EQ(status.error_code(), error_code);
}

// Check that a call to UpdateLMScores returns the expected status code.
void CheckUpdateLMScoresError(int64_t state, const std::vector<int>& utf8_syms,
                              int count, ::grpc::StatusCode error_code) {
  ServerAsyncImplMock server;
  ServerContext context;
  UpdateLMScoresRequest request;
  LMScores response;
  request.set_state(state);
  for (int utf8_sym : utf8_syms) {
    request.add_utf8_sym(utf8_sym);
  }
  request.set_count(count);
  const UpdateLMScoresRequest* request_ptr(&request);
  Status status = server.HandleRequest(&context, request_ptr, &response);
  ASSERT_EQ(status.error_code(), error_code);
}

void CheckUpdateLMScoresError(int64_t state, int utf8_sym, int count,
                              ::grpc::StatusCode error_code) {
  CheckUpdateLMScoresError(state, std::vector<int>{utf8_sym}, count,
                           error_code);
}

// Check that a call to UpdateLMScore updates correctly.
void CheckUpdateLMScoresContent(int state, int count) {
  ServerAsyncImplMock server;
  ServerContext context;
  UpdateLMScoresRequest request;
  LMScores response;
  request.set_state(state);
  // same symbol as context for ease of checking updates.
  const std::string symbol =
      nisaba::utf8::EncodeUnicodeChar(server.ModelStateSym(state));
  request.add_utf8_sym(server.ModelStateSym(state));
  request.set_count(count);
  const UpdateLMScoresRequest* request_ptr(&request);
  Status status = server.HandleRequest(&context, request_ptr, &response);
  ASSERT_TRUE(status.ok());
  // Check if the response matches the request
  ASSERT_EQ(response.probabilities_size(), 28);
  ASSERT_EQ(response.symbols_size(), 28);
  ASSERT_NEAR(response.normalization(), 28.0 + count, kFloatDelta);
  double rest_value =
      static_cast<double>(1.0) / static_cast<double>(28 + count);
  for (int i = 0; i < 28; i++) {
    if (response.symbols(i) == symbol) {
      ASSERT_NEAR(
          response.probabilities(i),
          static_cast<double>(1 + count) / static_cast<double>(28 + count),
          kFloatDelta);
    } else {
      ASSERT_NEAR(response.probabilities(i), rest_value, kFloatDelta);
    }
  }
}

}  // namespace

// The following tests are one-liners feeding in different sets of arguments
// to the fixture methods above.

TEST(ServerAsyncTest, GetLMScore_ReturnsAppErrorOnBadState) {
  CheckGetLMScoresError(999, ::grpc::StatusCode::INVALID_ARGUMENT);
}

TEST(ServerAsyncTest, GetLMScores_WorksOnStartState) {
  CheckGetLMScores(0);
}

TEST(ServerAsyncTest, GetLMScores_WorksOnOtherState) {
  CheckGetLMScores(0, "abcxyzff");
}

TEST(ServerAsyncTest, UpdateLMScore_ReturnsAppErrorOnBadSymbol) {
  CheckUpdateLMScoresError(2, 999, 1, ::grpc::StatusCode::INVALID_ARGUMENT);
}

TEST(ServerAsyncTest, UpdateLMScore_ReturnsAppErrorOnBadState) {
  CheckUpdateLMScoresError(-1, 1, 1, ::grpc::StatusCode::INVALID_ARGUMENT);
}

TEST(ServerAsyncTest, UpdateLMScore_ReturnsAppErrorOnBadCount) {
  CheckUpdateLMScoresError(2, 2, -1, ::grpc::StatusCode::INVALID_ARGUMENT);
}

TEST(ServerAsyncTest, UpdateLMScore_SetsLMScoreWitCountOne) {
  CheckUpdateLMScoresContent(0, 1);
}

TEST(ServerAsyncTest, UpdateLMScore_SetsLMScoreWitCountTen) {
  CheckUpdateLMScoresContent(0, 10);
}

TEST(ServerAsyncTest, GetLMScores_RejectsOverflowing64BitState) {
  CheckGetLMScoresError(1LL << 32, ::grpc::StatusCode::INVALID_ARGUMENT);
}

TEST(ServerAsyncTest, GetLMScores_AcceptsNegativeSentinelStates) {
  CheckGetLMScores(-1);
  CheckGetLMScores(-(1LL << 32) + 999);
}

TEST(ServerAsyncTest, GetNextState_Validates64BitState) {
  CheckGetNextState(-1, "", 0);
  CheckGetNextState(-(1LL << 32) + 999, "", 0);
  CheckGetNextStateError(1LL << 32, ::grpc::StatusCode::INVALID_ARGUMENT);
}

TEST(ServerAsyncTest,
     UpdateLMScore_RejectsUnallocatedPositiveStateWithoutMutatingStartState) {
  ServerAsyncImplMock server;
  ServerContext update_ctx;
  UpdateLMScoresRequest update_req;
  LMScores update_resp;
  update_req.set_state(1);
  update_req.add_utf8_sym('a');
  update_req.set_count(1);
  Status update_status =
      server.HandleRequest(&update_ctx, &update_req, &update_resp);
  EXPECT_EQ(update_status.error_code(), ::grpc::StatusCode::INVALID_ARGUMENT);

  ServerContext get_ctx;
  GetContextRequest get_req;
  LMScores get_resp;
  get_req.set_state(0);
  ASSERT_TRUE(server.HandleRequest(&get_ctx, &get_req, &get_resp).ok());
  EXPECT_NEAR(get_resp.normalization(), 28.0, kFloatDelta);
}

TEST(ServerAsyncTest, UpdateLMScore_RejectsOverflowing64BitStates) {
  CheckUpdateLMScoresError(1LL << 32, 'a', 1,
                           ::grpc::StatusCode::INVALID_ARGUMENT);
  CheckUpdateLMScoresError(-(1LL << 32) + 1, 'a', 1,
                           ::grpc::StatusCode::INVALID_ARGUMENT);
}

TEST(ServerAsyncTest, UpdateLMScore_RejectsNegativeSymbolsOnValidState) {
  CheckUpdateLMScoresError(0, -1, 1, ::grpc::StatusCode::INVALID_ARGUMENT);
  CheckUpdateLMScoresError(0, {-1, 'a'}, 1,
                           ::grpc::StatusCode::INVALID_ARGUMENT);
}

TEST(ServerAsyncTest, UpdateLMScore_RejectsNonPositiveCountOnValidState) {
  CheckUpdateLMScoresError(0, 'a', 0, ::grpc::StatusCode::INVALID_ARGUMENT);
  CheckUpdateLMScoresError(0, 'a', -1, ::grpc::StatusCode::INVALID_ARGUMENT);
}

// Verifies UpdateLMScores rejects counts exceeding kMaxUpdateCount while
// accepting the boundary value.
TEST(ServerAsyncTest, UpdateLMScore_RejectsExcessiveCount) {
  CheckUpdateLMScoresError(0, 'a', models::kMaxUpdateCount + 1,
                           ::grpc::StatusCode::INVALID_ARGUMENT);
  CheckUpdateLMScoresError(0, 'a', 2000000000,
                           ::grpc::StatusCode::INVALID_ARGUMENT);

  ServerAsyncImplMock server;
  ServerContext context;
  UpdateLMScoresRequest request;
  LMScores response;
  request.set_state(0);
  request.add_utf8_sym('a');
  request.set_count(models::kMaxUpdateCount);
  EXPECT_TRUE(server.HandleRequest(&context, &request, &response).ok());
}

// Verifies UpdateLMScores rejects symbol sequences exceeding
// kMaxUpdateUtf8Syms while accepting the boundary length.
TEST(ServerAsyncTest, UpdateLMScore_RejectsExcessiveUtf8Syms) {
  const std::vector<int> too_many_syms(models::kMaxUpdateUtf8Syms + 1, 'a');
  CheckUpdateLMScoresError(0, too_many_syms, 1,
                           ::grpc::StatusCode::INVALID_ARGUMENT);

  ServerAsyncImplMock server;
  ServerContext context;
  UpdateLMScoresRequest request;
  LMScores response;
  request.set_state(0);
  for (int i = 0; i < models::kMaxUpdateUtf8Syms; ++i) {
    request.add_utf8_sym('a');
  }
  request.set_count(1);
  EXPECT_TRUE(server.HandleRequest(&context, &request, &response).ok());
}

// Verifies UpdateLMScores on a PPM_AS_FST hub rejects excessive counts without
// mutating state probabilities.
TEST(ServerAsyncTest,
     UpdateLMScore_PpmAsFstRejectsExcessiveCountWithoutMutation) {
  const auto write_status = nisaba::file::WriteTempTextFile("vocab.txt", "ab");
  ASSERT_OK(write_status.status());
  const std::string vocab_path = write_status.value();

  ModelHubConfig hub_config;
  ModelConfig* model_config = hub_config.add_model_config();
  model_config->set_type(ModelConfig::PPM_AS_FST);
  model_config->mutable_storage()->set_vocabulary_file(vocab_path);
  model_config->mutable_storage()->mutable_ppm_options()->set_max_order(2);
  model_config->mutable_storage()->mutable_ppm_options()->set_static_model(
      false);

  ServerAsyncImplMock server(hub_config);
  EXPECT_EQ(std::remove(vocab_path.c_str()), 0);

  ServerContext update_ctx;
  UpdateLMScoresRequest update_req;
  LMScores update_resp;
  update_req.set_state(0);
  update_req.add_utf8_sym('a');
  update_req.set_count(models::kMaxUpdateCount + 1);
  EXPECT_EQ(
      server.HandleRequest(&update_ctx, &update_req, &update_resp).error_code(),
      ::grpc::StatusCode::INVALID_ARGUMENT);

  ServerContext get_ctx;
  GetContextRequest get_req;
  LMScores get_resp;
  get_req.set_state(0);
  ASSERT_TRUE(server.HandleRequest(&get_ctx, &get_req, &get_resp).ok());
  ASSERT_EQ(get_resp.probabilities_size(), 3);
  for (double prob : get_resp.probabilities()) {
    EXPECT_NEAR(prob, 1.0 / 3.0, kFloatDelta);
  }
}

}  // namespace grpc
}  // namespace mozolm
