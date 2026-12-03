#include "agent_storage/storage_engine.h"

#include <gtest/gtest.h>
#include <string_view>

TEST(StorageEngineSmokeTest, HasExpectedProjectName) {
    EXPECT_EQ(agent_storage::project_name(), std::string_view{"agent-aware-storage"});
}
