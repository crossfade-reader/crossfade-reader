#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <map>
#include <numeric>
#include <string>
#include <vector>

#include "Epub.h"
#include "LibraryBuilder.h"
#include "LibraryIndexFile.h"

using namespace library;

namespace {

constexpr char INDEX[] = "/.crosspoint/library.idx";

std::string numbered(const char* prefix, const unsigned value) {
  char text[32];
  std::snprintf(text, sizeof(text), "%s%04u", prefix, value);
  return text;
}

std::string pathAt(LibraryIndexFile& index, const SortOrder order, const uint16_t row) {
  const uint16_t ordinal = index.ordinalForRow(order, row);
  if (ordinal == 0xFFFF) return {};
  ClixRecord record{};
  if (!index.readRecord(ordinal, record)) return {};
  std::string path;
  return index.readPath(record, path) ? path : std::string();
}

class LibraryBuilderTest : public ::testing::Test {
 protected:
  BuildStats stats;

  void SetUp() override {
    fake::reset();
    bookMetadata.clear();
    fake::add("/books/a.epub");
    fake::add("/books/b.epub");
  }

  void initial() { ASSERT_TRUE(buildLibraryIndex("/", stats, true)); }
};

}  // namespace

TEST(LibraryBookFileTest, AcceptsBookFilesTheWalkLists) {
  EXPECT_TRUE(isLibraryBookFile("/books/book.epub"));
  EXPECT_TRUE(isLibraryBookFile("/books/notes.txt"));
  EXPECT_TRUE(isLibraryBookFile("/books/a/b/c/readme.md"));
  EXPECT_TRUE(isLibraryBookFile("/books/Comics/issue.xtc"));
  EXPECT_TRUE(isLibraryBookFile("/books/Comics/issue.xtch"));
  EXPECT_TRUE(isLibraryBookFile("/books/./book.epub"));
}

TEST(LibraryBookFileTest, ListsTheBooksFolderAloneInAnyCase) {
  EXPECT_TRUE(isLibraryBookFile("/Books/book.epub"));
  EXPECT_TRUE(isLibraryBookFile("/BOOKS/Essays/book.epub"));
  EXPECT_TRUE(isLibraryBookFile("books/book.epub"));
  for (const auto* alias : {"/", "//", "/./", ".", "./", ".//."}) {
    EXPECT_TRUE(isLibraryBookFile(std::string(alias) + "/books/book.epub")) << alias;
    EXPECT_FALSE(isLibraryBookFile(std::string(alias) + "/book.epub")) << alias;
  }
  // The card root, and every other folder, however close the name.
  for (const auto* path : {"book.epub", "/book.epub", "/notes.txt", "/Plain Story.txt", "/Essays/book.epub",
                           "/books.epub", "/books-old/book.epub", "/mybooks/book.epub", "/book/book.epub",
                           "/music/books/book.epub", "/fonts/book.epub", "/podcasts/feeds.txt", "/data/todo.txt",
                           "/audio-log.txt", "/Vocabulary.txt"}) {
    EXPECT_FALSE(isLibraryBookFile(path)) << path;
  }
  // Names that used to be left out at the root are ordinary folders inside /books.
  for (const auto* name : {"fonts", "dictionaries", "plugins", "sleep", "music", "podcasts", "data"}) {
    EXPECT_TRUE(isLibraryBookFile(std::string("/books/") + name + "/book.epub")) << name;
  }
}

TEST(LibraryBookFileTest, RejectsOtherFilesAndHiddenNames) {
  EXPECT_FALSE(isLibraryBookFile(""));
  EXPECT_FALSE(isLibraryBookFile("/books"));
  EXPECT_FALSE(isLibraryBookFile("/books/book.pdf"));
  EXPECT_FALSE(isLibraryBookFile("/books/book.epub.part"));
  EXPECT_FALSE(isLibraryBookFile("/.crosspoint/library.dirty"));
  EXPECT_FALSE(isLibraryBookFile("/.crosspoint/plugins/foo/README.md"));
  EXPECT_FALSE(isLibraryBookFile("/books/.plugins/foo/notes.txt"));
  EXPECT_FALSE(isLibraryBookFile("/books/.hidden/book.epub"));
  EXPECT_FALSE(isLibraryBookFile("/books/._book.epub"));
  EXPECT_FALSE(isLibraryBookFile("/._book.epub"));
}

TEST(LibraryBookFileTest, RejectsFirmwareWrittenTextFiles) {
  EXPECT_FALSE(isLibraryBookFile("/books/crash_report.txt"));
  EXPECT_FALSE(isLibraryBookFile("/books/My Clippings.txt"));
  EXPECT_FALSE(isLibraryBookFile("/books/MY CLIPPINGS.TXT"));
  EXPECT_FALSE(isLibraryBookFile("/books/Essays/My Clippings.txt"));
  EXPECT_TRUE(isLibraryBookFile("/books/My Clippings.txt/book.epub"));
  EXPECT_TRUE(isLibraryBookFile("/books/Not My Clippings.txt"));
}

TEST(LibraryBookFileTest, RejectsSystemFoldersWithoutHidingOrdinaryTextBooks) {
  EXPECT_FALSE(isLibraryBookFile("/books/XTCache/fontPos.txt"));
  EXPECT_FALSE(isLibraryBookFile("/books/Backup/XTCache/epub/book/language.txt"));
  EXPECT_FALSE(isLibraryBookFile("/books/System Volume Information/notes.txt"));
  EXPECT_TRUE(isLibraryBookFile("/books/fontPos.txt"));
  EXPECT_TRUE(isLibraryBookFile("/books/language.txt"));
  EXPECT_TRUE(isLibraryBookFile("/books/XTCacheArchive/book.txt"));
}

TEST_F(LibraryBuilderTest, SkipsSystemFolderContents) {
  fake::add("/books/XTCache/fontPos.txt");
  fake::add("/books/XTCache/epub/book/language.txt");
  fake::add("/books/System Volume Information/notes.txt");
  fake::add("/books/fontPos.txt");
  fake::add("/books/language.txt");
  fake::add("/books/XTCacheArchive/book.txt");

  initial();

  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  EXPECT_EQ(index.header().bookCount, 5u);
  EXPECT_EQ(fake::directoryEntriesByPath["/books/XTCache/fontPos.txt"], 0u);
  EXPECT_EQ(fake::directoryEntriesByPath["/books/XTCache/epub"], 0u);
  EXPECT_EQ(fake::directoryEntriesByPath["/books/System Volume Information/notes.txt"], 0u);
}

TEST_F(LibraryBuilderTest, ListsTheBooksFolderAloneWithoutScanningAnyOtherFolder) {
  // Books and CrossFade's own files outside /books, at the root and in folders of their own.
  const std::vector<std::string> outside = {"/Root Book.epub",     "/Plain Story.txt",   "/notes.md",
                                            "/Essays/essay.epub",  "/Essays/Deep/x.txt", "/books-old/old.epub",
                                            "/podcasts/feeds.txt", "/music/A/notes.txt", "/data/todo.txt",
                                            "/audio-log.txt",      "/Vocabulary.txt",    "/fonts/LICENSE.txt"};
  for (const auto& path : outside) fake::add(path);
  std::vector<std::string> expected = {"/books/a.epub", "/books/b.epub", "/books/Essays/inside.epub",
                                       "/books/podcasts/feeds.txt", "/books/Story.txt", "/books/Notes.md"};
  for (const auto& path : expected) fake::add(path);

  initial();

  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  std::vector<std::string> actual;
  for (uint16_t row = 0; row < index.bookCount(); row++) actual.push_back(pathAt(index, SortOrder::TitleAsc, row));
  std::sort(actual.begin(), actual.end());
  std::sort(expected.begin(), expected.end());
  EXPECT_EQ(actual, expected);
  // Another folder at the root is passed over by name: nothing in it is read.
  for (const auto& path : outside) {
    if (path.find('/', 1) != std::string::npos) EXPECT_EQ(fake::directoryEntriesByPath[path], 0u) << path;
  }
  for (const auto* folder : {"/Essays/Deep", "/music/A"}) EXPECT_EQ(fake::directoryEntriesByPath[folder], 0u);
}

TEST_F(LibraryBuilderTest, TheFolderKeepsItsOwnSpelling) {
  fake::reset();
  fake::add("/Books/Essays/one.epub");

  initial();

  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  ASSERT_EQ(index.bookCount(), 1u);
  EXPECT_EQ(pathAt(index, SortOrder::TitleAsc, 0), "/Books/Essays/one.epub");
}

TEST_F(LibraryBuilderTest, NoBooksFolderIsAnEmptyLibrary) {
  fake::reset();
  fake::add("/Root Book.epub");
  fake::add("/Essays/essay.epub");

  initial();

  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  EXPECT_EQ(index.bookCount(), 0u);
  EXPECT_EQ(fake::directoryEntriesByPath["/Essays/essay.epub"], 0u);

  // Walked from /books itself when it does not exist: the same empty, valid index.
  ASSERT_TRUE(buildLibraryIndex("/books", stats));
  ASSERT_TRUE(index.open(INDEX));
  EXPECT_EQ(index.bookCount(), 0u);
}

TEST_F(LibraryBuilderTest, RootAliasesAndSubRootsListTheSameBooks) {
  for (const auto* root : {"/", "//", "///", "/./", "/.//./", ".", "./", ".//.", "/books"}) {
    SCOPED_TRACE(root);
    fake::reset();
    fake::add("/books/sleep/book.epub");
    fake::add("/books/one.epub");
    fake::add("/sleep/book.epub");
    fake::add("/outside.epub");

    ASSERT_TRUE(buildLibraryIndex(root, stats));

    LibraryIndexFile index;
    ASSERT_TRUE(index.open(INDEX));
    std::vector<std::string> actual;
    for (uint16_t row = 0; row < index.bookCount(); row++) actual.push_back(pathAt(index, SortOrder::TitleAsc, row));
    std::sort(actual.begin(), actual.end());
    EXPECT_EQ(actual, (std::vector<std::string>{"/books/one.epub", "/books/sleep/book.epub"}));
    EXPECT_EQ(fake::directoryEntriesByPath["/sleep/book.epub"], 0u);
  }
}

TEST_F(LibraryBuilderTest, AScanRootOutsideBooksListsNothing) {
  for (const auto* root : {"/Essays", "/music", "/sleep-books", "/books-old"}) {
    SCOPED_TRACE(root);
    fake::reset();
    fake::add(std::string(root) + "/book.epub");

    ASSERT_TRUE(buildLibraryIndex(root, stats));

    LibraryIndexFile index;
    ASSERT_TRUE(index.open(INDEX));
    EXPECT_EQ(index.bookCount(), 0u);
    EXPECT_EQ(fake::directoryEntriesByPath[std::string(root) + "/book.epub"], 0u);
  }
}

TEST_F(LibraryBuilderTest, IndexFromBeforeTheBooksFolderIsRebuiltOnceKeepingHistoryAndMetadata) {
  fake::add("/books/notes.txt", "notes", 5);
  initial();
  const auto firstSeenByPath = [](LibraryIndexFile& index) {
    std::map<std::string, uint16_t> out;
    for (uint16_t ordinal = 0; ordinal < index.bookCount(); ordinal++) {
      ClixRecord record{};
      std::string path;
      if (index.readRecord(ordinal, record) && index.readPath(record, path)) out[path] = record.firstSeen;
    }
    return out;
  };
  for (const uint8_t old : {uint8_t{0}, uint8_t{1}}) {
    SCOPED_TRACE(old);
    // As an index written before the field (0), or by 6g's list of CrossFade files to skip (1).
    fake::files[INDEX]->bytes[offsetof(ClixHeader, filterVersion)] = old;
    std::map<std::string, uint16_t> before;
    {
      LibraryIndexFile index;
      EXPECT_FALSE(index.open(INDEX));  // stale filter: every reader rebuilds it
      ASSERT_TRUE(index.openForReconciliation(INDEX));
      before = firstSeenByPath(index);
    }
    ASSERT_EQ(before.size(), 3u);
    fake::parses = 0;

    ASSERT_TRUE(buildLibraryIndex("/", stats, true));

    EXPECT_EQ(fake::parses, 0u);
    EXPECT_EQ(stats.metadataReused, 3);
    {
      LibraryIndexFile index;
      ASSERT_TRUE(index.open(INDEX));
      EXPECT_EQ(index.header().filterVersion, CLIX_FILTER_VERSION);
      EXPECT_EQ(firstSeenByPath(index), before);
    }
    // The next entry finds it current and keeps it as it is.
    const auto rebuilt = fake::files[INDEX]->bytes;
    ASSERT_TRUE(buildLibraryIndex("/", stats, true));
    EXPECT_FALSE(stats.indexReplaced);
    EXPECT_EQ(fake::files[INDEX]->bytes, rebuilt);
  }
}

TEST_F(LibraryBuilderTest, ABookMovedOutOfTheFolderLeavesTheLibrary) {
  fake::add("/books/c.epub", "a book of its own size");
  initial();
  ASSERT_TRUE(Storage.rename("/books/c.epub", "/c.epub"));
  // As an index of 6g, which listed the whole card.
  fake::files[INDEX]->bytes[offsetof(ClixHeader, filterVersion)] = 1;

  ASSERT_TRUE(buildLibraryIndex("/", stats, true));

  EXPECT_TRUE(stats.indexReplaced);
  EXPECT_EQ(stats.removed, 1);
  EXPECT_EQ(stats.renamed, 0);
  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  ASSERT_EQ(index.bookCount(), 2u);
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 0), "/books/a.epub");
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 1), "/books/b.epub");
}

TEST_F(LibraryBuilderTest, XtcTitleAndAuthorComeFromTheFile) {
  fake::add("/books/Comics/one.xtc");
  fake::add("/books/Comics/two.xtch");
  bookMetadata["/books/Comics/one.xtc"] = {"Go Problems", "Cho Chikun", true};
  bookMetadata["/books/Comics/two.xtch"] = {"Sakata no Go", "Sakata Eio", true};
  initial();

  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  ASSERT_EQ(index.header().bookCount, 4u);
  bool sawXtc = false;
  bool sawXtch = false;
  for (uint16_t ordinal = 0; ordinal < index.header().bookCount; ordinal++) {
    ClixRecord record{};
    std::string path;
    std::string title;
    std::string author;
    ASSERT_TRUE(index.readRecord(ordinal, record));
    ASSERT_TRUE(index.readPath(record, path));
    if (path != "/books/Comics/one.xtc" && path != "/books/Comics/two.xtch") continue;
    ASSERT_TRUE(index.readTitle(record, title));
    ASSERT_TRUE(index.readAuthor(record, author));
    EXPECT_EQ(title, bookMetadata[path].title);
    EXPECT_EQ(author, bookMetadata[path].author);
    (path == "/books/Comics/one.xtc" ? sawXtc : sawXtch) = true;
  }
  EXPECT_TRUE(sawXtc);
  EXPECT_TRUE(sawXtch);
}

TEST_F(LibraryBuilderTest, UnchangedRebuildReusesMetadataAndDoesNotReplaceIndex) {
  initial();
  const auto old = fake::files[INDEX]->bytes;
  fake::parses = 0;

  ASSERT_TRUE(buildLibraryIndex("/", stats, true));

  EXPECT_EQ(fake::parses, 0u);
  EXPECT_EQ(stats.parsed, 0);
  EXPECT_EQ(stats.metadataReused, 2);
  EXPECT_FALSE(stats.indexReplaced);
  EXPECT_EQ(fake::files[INDEX]->bytes, old);
}

TEST_F(LibraryBuilderTest, FolderHeavyUnchangedReconciliationIoScalesLinearly) {
  const auto measure = [this](const unsigned count) {
    fake::reset();
    bookMetadata.clear();
    for (unsigned i = 0; i < count; i++) {
      fake::add("/books/folder" + numbered("", i) + "/books/book.txt");
    }
    if (!buildLibraryIndex("/", stats, false)) {
      ADD_FAILURE() << "initial build failed for " << count << " books";
      return 0u;
    }
    fake::resetIoCounters();
    if (!buildLibraryIndex("/", stats, false)) {
      ADD_FAILURE() << "unchanged build failed for " << count << " books";
      return 0u;
    }
    EXPECT_EQ(stats.metadataReused, count);
    EXPECT_FALSE(stats.indexReplaced);
    return fake::reads + fake::seeks;
  };

  const unsigned smallIo = measure(128);
  const unsigned largeIo = measure(256);
  EXPECT_LT(largeIo, smallIo * 3u);
}

TEST_F(LibraryBuilderTest, DirectoryEntriesAreEnumeratedOnce) {
  fake::add("/books/folder/c.txt");

  ASSERT_TRUE(buildLibraryIndex("/", stats, false));

  EXPECT_EQ(fake::directoryEntriesByPath["/books/a.epub"], 1u);
  EXPECT_EQ(fake::directoryEntriesByPath["/books/b.epub"], 1u);
  EXPECT_EQ(fake::directoryEntriesByPath["/books/folder"], 1u);
  EXPECT_EQ(fake::directoryEntriesByPath["/books/folder/c.txt"], 1u);
}

TEST_F(LibraryBuilderTest, DirectoryResumeFailureRetainsPreviousIndex) {
  initial();
  const auto old = fake::files[INDEX]->bytes;
  fake::add("/books/aa-folder/c.txt");
  fake::failDirectorySeek = true;

  EXPECT_FALSE(buildLibraryIndex("/", stats, false));
  EXPECT_EQ(fake::files[INDEX]->bytes, old);
}

TEST_F(LibraryBuilderTest, StagingAndIndexWritesAreBatched) {
  fake::reset();
  for (unsigned i = 0; i < 128; i++) fake::add("/books/book" + numbered("", i) + ".txt");

  ASSERT_TRUE(buildLibraryIndex("/", stats, false));

  EXPECT_LT(fake::writesByPath["/.crosspoint/library.stage"], 64u);
  EXPECT_LT(fake::writesByPath["/.crosspoint/library.new"], 32u);
}

TEST_F(LibraryBuilderTest, ParentDuplicateTrackingSurvivesDirectoryRecursion) {
  fake::add("/books/folder/c.txt");
  fake::duplicateDirectoryEntry("/books/a.epub");

  ASSERT_TRUE(buildLibraryIndex("/", stats, false));

  EXPECT_EQ(stats.books, 3);
  EXPECT_EQ(stats.duplicatesDropped, 1);
}

TEST_F(LibraryBuilderTest, TimestampAndSizeChangesParseOnlyTheChangedBook) {
  initial();
  fake::files["/books/a.epub"]->time++;
  fake::parses = 0;
  ASSERT_TRUE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(fake::parses, 1u);
  EXPECT_EQ(stats.metadataReused, 1);

  fake::files["/books/b.epub"]->bytes.push_back('x');
  fake::parses = 0;
  ASSERT_TRUE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(fake::parses, 1u);
  EXPECT_EQ(stats.metadataReused, 1);
}

TEST_F(LibraryBuilderTest, ZeroTimestampAndFailedExtractionAreNeverFresh) {
  fake::files["/books/a.epub"]->time = 0;
  bookMetadata["/books/b.epub"].success = false;
  initial();
  fake::parses = 0;

  ASSERT_TRUE(buildLibraryIndex("/", stats, true));

  EXPECT_EQ(fake::parses, 2u);
  EXPECT_EQ(stats.metadataReused, 0);
  EXPECT_TRUE(stats.indexReplaced);
}

TEST_F(LibraryBuilderTest, MetadataModeChangesInvalidateCachedMetadata) {
  initial();
  fake::parses = 0;

  ASSERT_TRUE(buildLibraryIndex("/", stats, false));
  EXPECT_EQ(fake::parses, 0u);
  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  EXPECT_EQ(index.header().metadataEnabled, 0);
  index.close();

  ASSERT_TRUE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(fake::parses, 2u);
}

TEST_F(LibraryBuilderTest, RebuildVotesFromSourceAuthorInsteadOfPriorCanonicalAuthor) {
  fake::add("/books/c.epub");
  bookMetadata["/books/a.epub"].author = "Victor Hugo";
  bookMetadata["/books/b.epub"].author = "Hugo Victor";
  bookMetadata["/books/c.epub"].author = "Hugo Victor";
  initial();
  ASSERT_TRUE(Storage.remove("/books/b.epub"));
  ASSERT_TRUE(Storage.remove("/books/c.epub"));
  fake::parses = 0;

  ASSERT_TRUE(buildLibraryIndex("/", stats, true));

  EXPECT_EQ(fake::parses, 0u);
  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  ClixRecord record{};
  std::string author;
  ASSERT_TRUE(index.readRecord(0, record));
  ASSERT_TRUE(index.readAuthor(record, author));
  EXPECT_EQ(author, "Victor Hugo");
}

TEST_F(LibraryBuilderTest, EqualBasenamesInDifferentFoldersReconcileIndependently) {
  fake::add("/books/one/same.epub");
  fake::add("/books/two/same.epub");
  bookMetadata["/books/one/same.epub"].title = "One";
  bookMetadata["/books/two/same.epub"].title = "Two";
  initial();
  fake::files["/books/two/same.epub"]->time++;
  fake::parses = 0;

  ASSERT_TRUE(buildLibraryIndex("/", stats, true));

  EXPECT_EQ(fake::parses, 1u);
  EXPECT_EQ(stats.metadataReused, 3);
}

TEST_F(LibraryBuilderTest, ArrivalOrderFollowsModificationTimeOverDiscoveryOrder) {
  // a and b exist with the default time; c lands with an older timestamp and d
  // with the newest, so file times, not walk or firstSeen order, decide.
  fake::add("/books/c.epub", "book c", /*time=*/0);
  fake::add("/books/d.epub", "book d", /*time=*/9);
  ASSERT_TRUE(buildLibraryIndex("/", stats, true));

  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 0), "/books/c.epub");
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 1), "/books/a.epub");
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 2), "/books/b.epub");
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 3), "/books/d.epub");
  EXPECT_EQ(pathAt(index, SortOrder::RecentDesc, 0), "/books/d.epub");
}

TEST_F(LibraryBuilderTest, AddedRemovedMovedAndRenamedBooksKeepArrivalOrder) {
  initial();
  fake::add("/books/c.epub");
  ASSERT_TRUE(buildLibraryIndex("/", stats, true));

  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 0), "/books/a.epub");
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 1), "/books/b.epub");
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 2), "/books/c.epub");
  index.close();

  ASSERT_TRUE(Storage.remove("/books/b.epub"));
  ASSERT_TRUE(Storage.rename("/books/a.epub", "/books/moved.epub"));
  ASSERT_TRUE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(stats.removed, 1);
  EXPECT_EQ(stats.renamed, 1);
  ASSERT_TRUE(index.open(INDEX));
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 0), "/books/moved.epub");
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 1), "/books/c.epub");
  index.close();

  ASSERT_TRUE(Storage.rename("/books/moved.epub", "/books/renamed.epub"));
  ASSERT_TRUE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(stats.renamed, 1);
  ASSERT_TRUE(index.open(INDEX));
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 0), "/books/renamed.epub");
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 1), "/books/c.epub");
}

TEST_F(LibraryBuilderTest, WholeFolderRenameWithUniqueSizePreservesArrivalOrder) {
  fake::add("/books/old/unique.epub", "a uniquely sized book");
  initial();
  ASSERT_TRUE(Storage.mkdir("/books/new"));
  ASSERT_TRUE(Storage.rename("/books/old/unique.epub", "/books/new/unique.epub"));
  fake::parses = 0;

  ASSERT_TRUE(buildLibraryIndex("/", stats, true));

  EXPECT_EQ(stats.renamed, 1);
  EXPECT_EQ(stats.removed, 0);
  EXPECT_EQ(fake::parses, 1u);
  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, 2), "/books/new/unique.epub");
}

TEST_F(LibraryBuilderTest, DuplicateDetectionRemainsBoundedAndFindsTrackedKeysAfterTheCap) {
  fake::duplicateDirectoryEntry("/books/a.epub");
  ASSERT_TRUE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(stats.books, 2);
  EXPECT_EQ(stats.duplicatesDropped, 1);
  EXPECT_FALSE(stats.dedupDegraded);

  fake::reset();
  bookMetadata.clear();
  for (unsigned i = 0; i <= LIBRARY_MAX_DEDUP_KEYS; i++) {
    fake::add("/books/book" + numbered("", i) + ".txt");
  }
  fake::duplicateDirectoryEntry("/books/book0000.txt");
  ASSERT_TRUE(buildLibraryIndex("/", stats, false));
  EXPECT_EQ(stats.books, LIBRARY_MAX_DEDUP_KEYS + 1);
  EXPECT_EQ(stats.duplicatesDropped, 1);
  EXPECT_TRUE(stats.dedupDegraded);
  EXPECT_LT(fake::delays, 2000u);
}

TEST_F(LibraryBuilderTest, ReadWriteCloseAndAllocationFailuresRetainPreviousIndex) {
  initial();
  const auto old = fake::files[INDEX]->bytes;

  fake::failRead = 0;
  EXPECT_FALSE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(fake::files[INDEX]->bytes, old);
  fake::failRead = -1;

  fake::files["/books/a.epub"]->time++;
  fake::failWrite = 0;
  EXPECT_FALSE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(fake::files[INDEX]->bytes, old);
  fake::failWrite = -1;

  fake::failWritePath = "/.crosspoint/library.new";
  EXPECT_FALSE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(fake::files[INDEX]->bytes, old);

  fake::failClosePath = "/.crosspoint/library.new";
  EXPECT_FALSE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(fake::files[INDEX]->bytes, old);

  fake::failAlloc = 3;
  EXPECT_FALSE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(fake::files[INDEX]->bytes, old);
  fake::failAlloc = -1;

  fake::failRename = 1;
  EXPECT_FALSE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(fake::files[INDEX]->bytes, old);
}

TEST_F(LibraryBuilderTest, TruncatedPersistedPathHashAbortsAndRetainsTheLiveIndex) {
  initial();
  auto& bytes = fake::files[INDEX]->bytes;
  ClixHeader header{};
  std::memcpy(&header, bytes.data(), sizeof(header));
  ClixRecord record{};
  std::memcpy(&record, bytes.data() + recordOffset(header, 0), sizeof(record));
  record.nameOff = header.nameLen - 4;
  std::memcpy(bytes.data() + recordOffset(header, 0), &record, sizeof(record));
  const auto corrupted = bytes;

  EXPECT_FALSE(buildLibraryIndex("/", stats, true));
  EXPECT_EQ(fake::files[INDEX]->bytes, corrupted);
  EXPECT_FALSE(Storage.exists("/.crosspoint/library.stage"));
  EXPECT_FALSE(Storage.exists("/.crosspoint/library.stage.f"));
}

TEST_F(LibraryBuilderTest, LibrariesPastOldGateAndAtFormatCeilingKeepAllOrders) {
  for (const unsigned count : {513u, static_cast<unsigned>(CLIX_MAX_RECORDS)}) {
    fake::reset();
    bookMetadata.clear();
    std::vector<unsigned> authorOrder(count);
    std::iota(authorOrder.begin(), authorOrder.end(), 0u);
    for (unsigned i = 0; i < count; i++) {
      const std::string path = "/books/book" + numbered("", i) + ".epub";
      fake::add(path);
      bookMetadata[path].title = numbered("Title ", count - 1 - i);
      bookMetadata[path].author = numbered("Writer ", (i * (count == 513 ? 257u : 2053u)) % count);
    }

    ASSERT_TRUE(buildLibraryIndex("/", stats, true)) << count;
    ASSERT_EQ(stats.books, count);
    EXPECT_FALSE(stats.ranksDegraded);

    if (count == CLIX_MAX_RECORDS) {
      const auto old = fake::files[INDEX]->bytes;
      fake::parses = 0;
      fake::resetIoCounters();
      ASSERT_TRUE(buildLibraryIndex("/", stats, true));
      EXPECT_EQ(fake::parses, 0u);
      EXPECT_EQ(stats.metadataReused, CLIX_MAX_RECORDS);
      EXPECT_FALSE(stats.indexReplaced);
      EXPECT_EQ(fake::files[INDEX]->bytes, old);
      EXPECT_LT(fake::delays, 10000u);
    }

    std::sort(authorOrder.begin(), authorOrder.end(), [count](const unsigned a, const unsigned b) {
      return (a * (count == 513 ? 257u : 2053u)) % count < (b * (count == 513 ? 257u : 2053u)) % count;
    });
    LibraryIndexFile index;
    ASSERT_TRUE(index.open(INDEX));
    for (uint16_t row = 0; row < count; row++) {
      EXPECT_EQ(pathAt(index, SortOrder::RecentAsc, row), "/books/book" + numbered("", row) + ".epub") << count << ':' << row;
      EXPECT_EQ(pathAt(index, SortOrder::TitleAsc, row), "/books/book" + numbered("", count - 1 - row) + ".epub")
          << count << ':' << row;
      EXPECT_EQ(pathAt(index, SortOrder::AuthorAsc, row), "/books/book" + numbered("", authorOrder[row]) + ".epub")
          << count << ':' << row;
    }
  }
}

TEST_F(LibraryBuilderTest, SortAllocationFailureProducesValidDegradedIndex) {
  fake::reset();
  for (unsigned i = 0; i < 513; i++) fake::add("/books/book" + numbered("", i) + ".txt");
  fake::failAlloc = 6;

  ASSERT_TRUE(buildLibraryIndex("/", stats, false));
  EXPECT_TRUE(fake::failureTriggered);
  EXPECT_TRUE(stats.ranksDegraded);
  EXPECT_TRUE(stats.indexReplaced);

  LibraryIndexFile index;
  ASSERT_TRUE(index.open(INDEX));
  EXPECT_EQ(index.bookCount(), 513);
}
