//
//  Created by ktiays on 2026/9/21.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameSubmissionStorage.h"
#include <thread>

#include "Support/TestSupport.h"

using namespace ipr::rendering;

namespace {

void recordsAreTheInFlightCount() {
    FrameSubmissionStorage storage;
    CHECK_EQUAL(storage.inFlightCount(), 0u);
    CHECK(storage.takeCompleted().empty());
    const uint64_t first = storage.beginSubmission(1.0);
    const uint64_t second = storage.beginSubmission(2.0);
    CHECK_EQUAL(first, 1u);
    CHECK_EQUAL(second, 2u);
    CHECK_EQUAL(storage.inFlightCount(), 2u);
    CHECK_EQUAL(storage.submissions(), 2u);
    // Nothing has completed: taking removes nothing.
    CHECK(storage.takeCompleted().empty());
    CHECK_EQUAL(storage.inFlightCount(), 2u);
}

void cancellationReleasesAnUncommittedRecord() {
    FrameSubmissionStorage storage;
    const uint64_t first = storage.beginSubmission(1.0);
    const uint64_t second = storage.beginSubmission(2.0);
    CHECK(storage.cancelSubmission(second));
    CHECK_FALSE(storage.cancelSubmission(second));
    CHECK_EQUAL(storage.inFlightCount(), 1u);
    CHECK_EQUAL(storage.inFlightSubmissions().size(), 1u);
    CHECK_EQUAL(storage.inFlightSubmissions().front(), first);
    // A cancelled submission number is never reused.
    CHECK_EQUAL(storage.beginSubmission(3.0), 3u);
}

void completionFromAnotherThreadIsTakenInOrder() {
    FrameSubmissionStorage storage;
    const uint64_t first = storage.beginSubmission(1.0);
    const uint64_t second = storage.beginSubmission(2.0);
    const uint64_t third = storage.beginSubmission(3.0);
    std::thread([&] {
        storage.recordCompletion(second, true, 5.0, 4.0, 4.5);
        storage.recordCompletion(first, false, 4.0, 3.0, 3.5);
    }).join();
    // Completion frees the slots at once, on the completing thread; the records stay until taken.
    CHECK_EQUAL(storage.inFlightCount(), 1u);
    CHECK_EQUAL(storage.recordCount(), 3u);
    const auto taken = storage.takeCompleted();
    CHECK_EQUAL(taken.size(), 2u);
    CHECK_EQUAL(taken[0].submission, first);
    CHECK(taken[0].status == ipr::FrameStatus::error);
    CHECK(taken[0].completed);
    CHECK_NEAR(taken[0].committedAt, 1.0, 0.0);
    CHECK_NEAR(taken[0].completedAt, 4.0, 0.0);
    CHECK_NEAR(taken[0].gpuStart, 3.0, 0.0);
    CHECK_NEAR(taken[0].gpuEnd, 3.5, 0.0);
    CHECK_EQUAL(taken[1].submission, second);
    CHECK(taken[1].status == ipr::FrameStatus::completed);
    CHECK_EQUAL(storage.inFlightCount(), 1u);
    CHECK_EQUAL(storage.recordCount(), 1u);
    CHECK_EQUAL(storage.inFlightSubmissions().front(), third);
    CHECK(storage.takeCompleted().empty());
}

void unknownAndRepeatedCompletionsAreIgnored() {
    FrameSubmissionStorage storage;
    storage.recordCompletion(42, true, 1.0, 0.0, 0.0);
    CHECK(storage.takeCompleted().empty());
    const uint64_t first = storage.beginSubmission(1.0);
    storage.recordCompletion(first, false, 2.0, 1.5, 1.75);
    // The first recorded outcome stands; a later callback cannot turn a failure into a success.
    storage.recordCompletion(first, true, 3.0, 2.5, 2.75);
    const auto taken = storage.takeCompleted();
    CHECK_EQUAL(taken.size(), 1u);
    CHECK(taken[0].status == ipr::FrameStatus::error);
    CHECK_NEAR(taken[0].completedAt, 2.0, 0.0);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"recordsAreTheInFlightCount", recordsAreTheInFlightCount},
        {"cancellationReleasesAnUncommittedRecord", cancellationReleasesAnUncommittedRecord},
        {"completionFromAnotherThreadIsTakenInOrder", completionFromAnotherThreadIsTakenInOrder},
        {"unknownAndRepeatedCompletionsAreIgnored", unknownAndRepeatedCompletionsAreIgnored},
    });
}
