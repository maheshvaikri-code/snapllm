#include "snapllm/document_store.h"
#include "snapllm/server_security.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>

using namespace snapllm;
namespace fs = std::filesystem;

namespace {
int failures = 0;

void check(bool ok, const std::string& what, const std::string& detail = "") {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << ": " << detail << "\n";
}

bool starts_character(const std::string& text, size_t position) {
    return position >= text.size() || (static_cast<unsigned char>(text[position]) & 0xC0U) != 0x80U;
}

/// Every passage is short enough, whole characters, and nothing of the text is missing.
void check_cut(const std::string& text, size_t size, const std::string& what) {
    const auto passages = cut_into_passages(text, size);
    size_t covered = 0;
    for (const auto& passage : passages) {
        check(passage.size > 0 && passage.size <= size, what + ": size", std::to_string(passage.size));
        check(starts_character(text, passage.start) && starts_character(text, passage.start + passage.size), what + ": characters");
        for (size_t i = covered; i < passage.start; ++i) {
            check(std::string(" \n\t\r\f").find(text[i]) != std::string::npos, what + ": left out", std::to_string(i));
        }
        covered = std::max<size_t>(covered, passage.start + passage.size);
    }
    for (size_t i = covered; i < text.size(); ++i) {
        check(std::string(" \n\t\r\f").find(text[i]) != std::string::npos, what + ": end left out", std::to_string(i));
    }
}

Document document(const std::string& name, const std::string& text, const std::vector<std::vector<float>>& vectors,
                  size_t size = 1000) {
    Document made;
    made.name = name;
    made.text = text;
    made.passages = cut_into_passages(text, size);
    made.dimensions = vectors.front().size();
    for (size_t i = 0; i < made.passages.size(); ++i) {
        const auto& vector = vectors[i % vectors.size()];
        made.vectors.insert(made.vectors.end(), vector.begin(), vector.end());
    }
    return made;
}

void check_cutting() {
    check(cut_into_passages("", 100).empty() && cut_into_passages(" \n\f \n", 100).empty(), "nothing to cut");
    std::string prose;
    for (int i = 0; i < 60; ++i) prose += "Sentence number " + std::to_string(i) + " is here. " + (i % 7 == 6 ? "\n\n" : "");
    std::string chinese;
    for (int i = 0; i < 200; ++i) chinese += i % 9 == 8 ? "\u3002" : "\u6587";
    std::string emoji;
    for (int i = 0; i < 200; ++i) emoji += "\U0001F600";
    for (const size_t size : {32, 50, 100, 333, 1000}) {
        check_cut(prose, size, "prose");
        check_cut(chinese, size, "Chinese");
        check_cut(emoji, size, "emoji");
        check_cut(std::string(3000, 'x'), size, "one long word");
        check_cut("One page.\f\fThird page. " + prose + "\f" + chinese, size, "pages");
    }
    for (const auto& passage : cut_into_passages(prose, 200)) {
        const std::string text = prose.substr(passage.start, passage.size);
        check(text.back() == '.' && text.rfind("Sentence", 0) == 0, "whole sentences", text);
    }
    const auto pages = cut_into_passages("One.\f\fThree.", 100);
    check(pages.size() == 2 && pages[0].page == 1 && pages[1].page == 3, "page numbers");
    check(cut_into_passages("No pages.", 100)[0].page == 0, "without pages");
    check(shortened("\u00e4\u00e4", 3) == "\u00e4" && shortened("abc", 3) == "abc", "shortened");
}

void check_words() {
    using Words = std::vector<std::string>;
    check(words_of("Hello, WORLD! INV-2031/7") == Words{"hello", "world", "inv", "2031", "7"}, "words");
    check(words_of("\u00c4rger \u041c\u043e\u0441\u043a\u0432\u0430 \u201cx\u201d") ==
              Words{"\u00e4rger", "\u043c\u043e\u0441\u043a\u0432\u0430", "x"}, "other letters");
    check(words_of("\u6771\u4eac\u90fd") == Words{"\u6771", "\u6771\u4eac", "\u4eac\u90fd"}, "pairs of signs");
    check(words_of(std::string(100, 'a')).empty(), "very long word");
}

void check_search() {
    const auto make = [](const std::string& name, const std::string& text, std::vector<float> vector) {
        Document made = document(name, text, {std::move(vector)});
        made.index_words();
        return std::make_shared<const Document>(std::move(made));
    };
    std::vector<std::shared_ptr<const Document>> documents{
        make("cats.txt", "Cats sleep a lot.", {1, 0, 0}), make("empty.txt", " ", {1, 0, 0}),
        make("dogs.txt", "Dogs like walks.", {0.8F, 0.6F, 0}), make("bill.txt", "Invoice INV-77 is due.", {0, 0, 1})};
    auto found = search_documents(documents, {1, 0, 0}, "Which animal sleeps?", 2);
    check(found.size() == 2 && found[0].document->name == "cats.txt" && found[1].document->name == "dogs.txt", "by meaning");
    check(std::abs(found[0].similarity - 1.0F) < 1e-5F && std::abs(found[1].similarity - 0.8F) < 1e-5F, "similarity");
    found = search_documents(documents, {0.6F, 0.8F, 0}, "INV-77", 2);
    found.erase(std::remove_if(found.begin(), found.end(), [](const auto& one) { return one.document->name != "bill.txt"; }), found.end());
    check(found.size() == 1, "by words, although the meaning does not fit");
    check(search_documents({}, {1, 0, 0}, "x", 5).empty(), "no documents");
    check(search_documents(documents, {1, 0, 0}, "", 50).size() == 3, "all passages at most");

    const std::string text = question_with_passages("What is due?", found);
    check(text.find("[1] bill.txt\nInvoice INV-77 is due.") != std::string::npos &&
              text.substr(text.size() - 22) == "Question: What is due?", "text for the model", text);
    // The mark of a picture belongs to the question, never to a document
    auto marked = std::make_shared<Document>(document("a\x1F\x1E\x1F.txt", "One \x1F\x1E\x1Ftwo.", {{1, 0, 0}}));
    const std::string clean = question_with_passages("\x1F\x1E\x1FWho?", {{marked, 0, 1.0F}});
    check(clean.find('\x1E') == clean.rfind('\x1E') && clean.find("One two.") != std::string::npos, "documents bring no pictures", clean);

    check(embedding_prefixes("nomic-embed-text-v1.5").question == "search_query: " &&
              embedding_prefixes("intfloat/multilingual-e5-large").document == "passage: " &&
              embedding_prefixes("Qwen3_Embedding_0.6B").document.empty() &&
              !embedding_prefixes("Qwen3_Embedding_0.6B").question.empty() &&
              embedding_prefixes("bge-m3").question.empty(), "prefixes");
}

std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

/// Files are encrypted, and only open in their own place with their own key.
void check_encrypted_files(const fs::path& folder) {
    std::string error;
    bool replaced = false;
    const fs::path here = folder / "here", away = folder / "away", files = folder / "files";
    encryption::SecretBox secrets(here), other_secrets(away);
    DocumentCollection made;
    made.name = "Secret plans";
    made.owner = "key_a";
    std::string first, second;
    {
        DocumentKeys keys(here / "document_keys.json", secrets);
        DocumentStore store(files, keys);
        check(store.create(made, error), "create", error);
        first = store.add(made.id, document("merger.txt", "We buy the harbour", {{1, 0}}), "h", 500, replaced, error)->id;
        second = store.add(made.id, document("other.txt", "Nothing special", {{0, 1}}), "h", 500, replaced, error)->id;
    }
    const auto path = [&](const std::string& id) { return files / made.id / (id + ".document"); };
    for (const auto& file : {path(first), path(second), files / made.id / "collection.json", here / "document_keys.json"}) {
        const std::string text = read(file);
        check(!text.empty() && text.find("harbour") == std::string::npos && text.find("merger") == std::string::npos &&
                  text.find("Secret plans") == std::string::npos, "not readable", file.string());
    }
    const auto opens = [&](DocumentKeys& keys) {
        DocumentStore store(files, keys);
        const auto documents = store.open(made.id, error);
        return store.unreadable() == 0 && documents && documents->size() == 2 && (*documents)[0]->text == "We buy the harbour";
    };
    DocumentKeys keys(here / "document_keys.json", secrets);
    check(opens(keys), "read again", error);

    // Exchanged or changed files
    const std::string one = read(path(first)), two = read(path(second));
    std::ofstream(path(first), std::ios::binary) << two;
    check(!opens(keys), "a file in the place of another one");
    std::string changed = one;
    changed.back() ^= 1;
    std::ofstream(path(first), std::ios::binary) << changed;
    check(!opens(keys), "a changed file");
    Document readable = document("merger.txt", "We buy the harbour", {{1, 0}});
    readable.id = first;
    std::ofstream(path(first), std::ios::binary) << document_to_file(readable);
    check(!opens(keys), "a file that is not encrypted");
    std::ofstream(path(first), std::ios::binary) << one;

    // Another computer, first without the key
    DocumentKeys none(away / "document_keys.json", other_secrets);
    {
        DocumentStore store(files, none);
        check(store.list().empty() && store.unreadable() == 1 && fs::exists(path(first)), "without the key nothing is deleted");
    }
    const std::string backup = DocumentKeys::to_backup(read(here / "document_keys.json"), secrets);
    const auto own = none.seal("own", "x", error);
    check(own.has_value(), "a key of its own", error);
    const auto brought = DocumentKeys::from_backup(backup, other_secrets, error);
    check(brought.has_value(), "keys from a backup", error);
    const std::string both = DocumentKeys::combine(read(away / "document_keys.json"), *brought);
    check(DocumentKeys::combine(both, *brought) == both, "adding keys twice changes nothing");
    security::write_private_file(away / "document_keys.json", both);
    DocumentKeys combined(away / "document_keys.json", other_secrets);
    check(opens(combined) && combined.open(*own, "x") == "own", "both keys work", error);
    check(!combined.open(*own, "y") && !combined.open("own", "x") && !combined.open(own->substr(0, 40), "x"), "wrong content");

    // A lost encryption key: no new key hides it
    fs::remove(away / "encryption_key");
    encryption::SecretBox lost(away);
    DocumentKeys locked(away / "document_keys.json", lost);
    error.clear();
    check(!locked.seal("x", "x", error) && !error.empty() && read(away / "document_keys.json") == both, "a lost key is reported");

    // Development versions saved everything readable
    const fs::path earlier = folder / "earlier" / made.id;
    fs::create_directories(earlier);
    std::ofstream(earlier / (first + ".document"), std::ios::binary) << document_to_file(readable);
    std::ofstream(earlier / "collection.json") << R"({"version":1,"id":")" + made.id + R"(","name":"Old plans","owner":"a","shared":false,)"
        R"("created_at":1,"model":"m","model_hash":"","dimensions":2,"passage_size":500,"document_prefix":"","question_prefix":"",)"
        R"("documents":[{"id":")" + first + R"(","name":"merger.txt","created_at":1,"bytes":18,"passages":1}]})";
    for (int start = 0; start < 2; ++start) {
        DocumentStore store(folder / "earlier", keys);
        const auto documents = store.open(made.id, error);
        check(documents && documents->size() == 1 && documents->front()->text == "We buy the harbour", "earlier files", error);
        check(read(earlier / "collection.json").find("Old plans") == std::string::npos &&
                  read(earlier / (first + ".document")).find("harbour") == std::string::npos, "are encrypted now");
    }
}

void check_store(const fs::path& folder) {
    encryption::SecretBox secrets(folder.string() + "-key");
    DocumentKeys keys(fs::path(folder.string() + "-key") / "document_keys.json", secrets);
    std::string error;
    bool replaced = false;
    DocumentCollection made;
    std::string first;
    {
        DocumentStore store(folder, keys);
        made.name = "Contracts";
        made.owner = "key_a";
        made.model = "bge";
        check(store.create(made, error) && made.id.size() == 20, "create", error);
        DocumentCollection again = made;
        check(!store.create(again, error) && !error.empty(), "the same name twice");
        again.owner = "key_b";
        check(store.create(again, error), "the same name of someone else");
        check(store.open(made.id, error)->empty(), "open an empty collection");

        const auto one = store.add(made.id, document("a.txt", "Alpha text", {{1, 0}}), "hash", 500, replaced, error);
        check(one && !replaced && one->passages == 1 && one->bytes == 10, "add", error);
        first = one ? one->id : "";
        check(store.find(made.id)->passage_size == 500 && store.find(made.id)->dimensions == 2, "kept with the first document");
        check(!store.add(made.id, document("b.txt", "x", {{1, 0, 0}}), "hash", 500, replaced, error) && !error.empty(), "other size");
        check(!store.add(made.id, document("b.txt", "x", {{1, 0}}), "other", 500, replaced, error), "other model");
        check(store.add(made.id, document("b.txt", "Beta text", {{0, 1}}), "", 500, replaced, error).has_value(), "unknown model file", error);
        const auto newer = store.add(made.id, document("a.txt", "Alpha is new", {{1, 0}}), "hash", 500, replaced, error);
        check(newer && replaced && store.find(made.id)->documents.size() == 2, "replace");
        check(!fs::exists(folder / made.id / (first + ".document")), "the old file is deleted");
        error.clear();
        check(!store.add("col_0000000000000000", document("a", "x", {{1, 0}}), "", 1, replaced, error) && error.empty(), "no collection");
        check(!fs::exists(folder / "col_0000000000000000"), "no folder without a collection");
        check(store.update(made.id, "Papers", true, error) && store.find(made.id)->shared, "update", error);
    }
#ifndef _WIN32
    for (const auto& file : fs::recursive_directory_iterator(folder)) {
        if (file.is_regular_file()) {
            check((file.status().permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none, "private files", file.path().string());
        }
    }
#endif
    std::ofstream(folder / made.id / "doc_0123456789abcdef.document") << "left over";
    std::ofstream(folder / made.id / "notes.txt") << "not ours";
    fs::create_directories(folder / "col_00000000000000aa");
    fs::create_directories(folder / "other");
    {
        DocumentStore store(folder, keys, 1);
        const auto collection = store.find(made.id);
        check(collection && collection->name == "Papers" && collection->shared && collection->documents.size() == 2, "after a restart");
        check(!fs::exists(folder / made.id / "doc_0123456789abcdef.document") && !fs::exists(folder / "col_00000000000000aa"), "tidied up");
        check(fs::exists(folder / made.id / "notes.txt") && fs::exists(folder / "other"), "files of others stay");
        const auto opened = store.open(made.id, error);
        check(opened && opened->size() == 2, "read", error);
        const auto found = search_documents(*opened, {1, 0}, "new alpha", 1);
        check(found.size() == 1 && found[0].document->passage_text(0) == "Alpha is new", "search after reading");

        DocumentCollection second;
        second.name = "Second";
        second.owner = "key_a";
        store.create(second, error);
        check(store.memory() > 0, "in memory");
        store.add(second.id, document("c.txt", "Gamma", {{1, 0}}), "", 500, replaced, error);
        const size_t after = store.memory();
        store.remove(second.id, error);
        check(after > 0 && store.memory() == 0, "the other collection was dropped from memory", std::to_string(store.memory()));

        // Requests at the same time
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&, t] {
                std::string problem;
                bool again = false;
                for (int i = 0; i < 10; ++i) {
                    const auto added = store.add(made.id, document("t" + std::to_string(t), "text", {{1, 0}}), "hash", 500, again, problem);
                    if (!added) std::cerr << "FAIL add: " << problem << "\n";
                    const auto all = store.open(made.id, problem);
                    if (!all) std::cerr << "FAIL open: " << problem << "\n";
                }
            });
        }
        for (auto& thread : threads) thread.join();
        check(store.find(made.id)->documents.size() == 6 && store.open(made.id, error)->size() == 6, "at the same time");
        size_t files = 0;
        for (const auto& file : fs::directory_iterator(folder / made.id)) files += file.path().extension() == ".document";
        check(files == 6, "one file for each document", std::to_string(files));

        const std::string id = store.find(made.id)->documents.front().id;
        check(store.remove_document(made.id, id, error) && !store.remove_document(made.id, id, error), "delete a document");
    }
    {
        DocumentStore store(folder, keys);
        const auto damaged = store.find(made.id)->documents.front();
        std::ofstream(folder / made.id / (damaged.id + ".document")) << "damaged";
        check(!store.open(made.id, error) && error.find(damaged.name) != std::string::npos, "damaged document", error);
        check(store.remove_document(made.id, damaged.id, error) && store.open(made.id, error).has_value(), "usable without it", error);
        const auto rest = store.find(made.id);
        for (const auto& info : rest->documents) store.remove_document(made.id, info.id, error);
        check(store.find(made.id)->dimensions == 0, "any model for the next document");
        check(store.remove(made.id, error) && !fs::exists(folder / made.id), "delete a collection", error);
        error.clear();
        check(!store.remove(made.id, error) && error.empty(), "delete it twice");
    }
    const fs::path newer = folder / "col_00000000000000bb";
    fs::create_directories(newer);
    std::ofstream(newer / "collection.json") << R"({"version": 99})";
    std::ofstream(newer / "doc_0123456789abcdef.document") << "future";
    check(!DocumentStore(folder, keys).find("col_00000000000000bb") && fs::exists(newer / "doc_0123456789abcdef.document"),
          "files of a newer version are left alone");
}

void check_file() {
    Document made = document("n\u00e4me", "Some text.", {{0.5F, -1.0F}});
    made.id = "doc_0123456789abcdef";
    const std::string file = document_to_file(made);
    const auto read = document_from_file(file);
    check(read && read->name == made.name && read->text == made.text && read->vectors == made.vectors, "written and read");
    for (size_t i = 0; i < file.size(); i += 3) check(!document_from_file(file.substr(0, i)), "cut off", std::to_string(i));
    std::string wrong = file;
    wrong.replace(wrong.find("[[0,10,0]]"), 10, "[[5,10,0]]");
    check(!document_from_file(wrong), "passage outside the text");
}

/// Prints how long a search of the largest collection takes.
void measure() {
    Document large;
    large.name = "large";
    large.dimensions = 768;
    for (int i = 0; i < 4'500'000; ++i) large.text += "word" + std::to_string(i * 7919 % 30011) + (i % 12 == 11 ? ". " : " ");
    large.passages = cut_into_passages(large.text, 1000);
    if (large.passages.size() > DocumentStore::kMaxPassages) large.passages.resize(DocumentStore::kMaxPassages);
    large.vectors.assign(large.passages.size() * 768, 0.036F);
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    const auto start = now();
    large.index_words();
    const auto indexed = now();
    const auto shared = std::make_shared<const Document>(std::move(large));
    search_documents({shared}, std::vector<float>(768, 0.036F), "Where is word17 next to word4711?", 5);
    std::cout << shared->passages.size() << " passages, " << shared->memory() / 1000000 << " MB: words "
              << ms(start, indexed) << " ms, search " << ms(indexed, now()) << " ms\n";
}
}  // namespace

int main(int argc, char**) {
    if (argc > 1) {
        measure();
        return 0;
    }
    const fs::path folder = fs::temp_directory_path() / ("snapllm-documents-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check_cutting();
    check_words();
    check_search();
    check_file();
    check_store(folder / "store");
    check_encrypted_files(folder / "encrypted");
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    std::cout << failures << " failures\n";
    return failures ? 1 : 0;
}
