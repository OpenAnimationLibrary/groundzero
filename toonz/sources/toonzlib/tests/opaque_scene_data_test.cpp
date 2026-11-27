// SPDX-License-Identifier: BSD-3-Clause

// Scene data this version does not know is kept, not dropped: a top-level tag
// the loader does not recognise is read verbatim and every save of the whole
// scene writes it back with its attributes and content unchanged, and a tag a
// loader skips below the top level is recorded by its path.
//
//   top_level_tags_survive_a_save     two unknown tags, one self-closing, load,
//                                     save twice and load again: the same
//                                     attributes and content, bytes of the
//                                     content included, and no unrecognized
//                                     scene data
//   tags_past_the_limit_are_reported  more than ToonzScene::maxOpaqueSceneTags
//                                     tags: the first are kept, the rest are
//                                     recorded as unrecognized
//   skipped_nested_tags_are_recorded  an unknown effect parameter is skipped
//                                     by the loader and named by its path
//   capture_limit_counts_content_only content exactly as long as the limit is
//                                     kept, one byte more is refused, and the
//                                     stream goes on after the end tag (W8-39)

#include "toonz/preferences.h"
#include "toonz/toonzscene.h"
#include "toonz/txsheet.h"
#include "tconvert.h"
#include "tenv.h"
#include "texception.h"
#include "tfilepath.h"
#include "tstream.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

const char* const kFuture =
    "<gzFutureData kind=\"plain\" other='x'> kept  <inner a='1'>text</inner> "
    "</gzFutureData>";
const char* const kFlag = "<gzFlag mode=\"x\"/>";

QByteArray sceneText(const QByteArray& body) {
  return "<tnz version='71.1' framecount='1'>" + body + "</tnz>";
}

QString write(const QString& dir, const QString& name, const QByteArray& text) {
  const QString path = QDir(dir).filePath(name);
  QFile file(path);
  require(file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
              file.write(text) == text.size(),
          "cannot write " + path.toStdString());
  return path;
}

QByteArray read(const QString& path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "cannot read " + path.toStdString());
  return file.readAll();
}

TFilePath filePath(const QString& path) { return TFilePath(path.toStdWString()); }

void load(ToonzScene& scene, const QString& path) {
  try {
    scene.loadTnzFile(filePath(path));
  } catch (const TException& error) {
    throw std::runtime_error(::to_string(error.getMessage()));
  }
}

void sameTags(const ToonzScene& a, const ToonzScene& b, const char* label) {
  const auto& left  = a.getOpaqueSceneTags();
  const auto& right = b.getOpaqueSceneTags();
  require(left.size() == right.size(), std::string(label) + ": tag count");
  for (size_t i = 0; i < left.size(); ++i)
    require(left[i].name == right[i].name &&
                left[i].attributes == right[i].attributes &&
                left[i].content == right[i].content &&
                left[i].selfClosing == right[i].selfClosing,
            std::string(label) + ": tag " + left[i].name + " differs");
}

void topLevelTagsSurviveASave(const QString& dir) {
  const QString source =
      write(dir, "kept.tnz", sceneText(QByteArray(kFuture) + kFlag));
  ToonzScene first;
  load(first, source);
  require(!first.hasUnrecognizedSceneData(), "a kept tag was reported lost");
  const auto& tags = first.getOpaqueSceneTags();
  require(tags.size() == 2, "expected two kept tags");
  require(tags[0].name == "gzFutureData" && !tags[0].selfClosing &&
              tags[0].attributes.at("kind") == "plain" &&
              tags[0].attributes.at("other") == "x" &&
              tags[0].content == " kept  <inner a='1'>text</inner> ",
          "the first tag was not read verbatim");
  require(tags[1].name == "gzFlag" && tags[1].selfClosing &&
              tags[1].attributes.at("mode") == "x",
          "the self-closing tag was not read as such");

  const QString copy = QDir(dir).filePath("copy.tnz");
  first.saveCopy(filePath(copy));
  const QByteArray saved = read(copy);
  require(saved.contains("<gzFutureData kind=\"plain\" other=\"x\"> kept  "
                         "<inner a='1'>text</inner> </gzFutureData>"),
          "the saved scene lacks the first tag's content as it was");
  require(saved.contains("<gzFlag mode=\"x\"/>"),
          "the saved scene lacks the self-closing tag");

  ToonzScene second;
  load(second, copy);
  sameTags(first, second, "second load");
  require(!second.hasUnrecognizedSceneData(), "the reload lost a tag");
  const QString again = QDir(dir).filePath("again.tnz");
  second.saveCopy(filePath(again));
  const auto tail = [](const QByteArray& text) {
    return text.mid(text.indexOf("<gzFutureData"));
  };
  require(tail(read(again)) == tail(saved),
          "a second save wrote different bytes for the kept tags");
}

void tagsPastTheLimitAreReported(const QString& dir) {
  QByteArray body;
  const int count = int(ToonzScene::maxOpaqueSceneTags) + 1;
  for (int i = 0; i < count; ++i)
    body += "<gzTag" + QByteArray::number(i) + ">x</gzTag" +
            QByteArray::number(i) + ">";
  ToonzScene scene;
  load(scene, write(dir, "many.tnz", sceneText(body)));
  require(scene.getOpaqueSceneTags().size() == ToonzScene::maxOpaqueSceneTags,
          "the tags up to the limit were not kept");
  const auto& lost = scene.getUnrecognizedSceneTags();
  require(lost.size() == 1 && lost[0] == "gzTag" + std::to_string(count - 1),
          "the tag past the limit was not reported as unrecognized");
}

void skippedNestedTagsAreRecorded(const QString& dir) {
  const QByteArray text = sceneText(
      "<xsheet><fxnodes><internal><fxnode><invertFx id='100'><params>"
      "<unknownParam><a>1</a></unknownParam></params></invertFx></fxnode>"
      "</internal></fxnodes></xsheet>");
  ToonzScene scene;
  load(scene, write(dir, "nested.tnz", text));
  const auto& skipped = scene.getSkippedNestedTags();
  require(skipped.size() == 1 && scene.getSkippedNestedTagCount() == 1,
          "expected one skipped nested tag");
  const std::string suffix = "invertFx/params/unknownParam";
  require(skipped[0].size() > suffix.size() &&
              skipped[0].compare(skipped[0].size() - suffix.size(),
                                 suffix.size(), suffix) == 0 &&
              skipped[0].rfind("tnz/", 0) == 0,
          "the skipped tag's path was " + skipped[0]);
  require(scene.getOpaqueSceneTags().empty(),
          "a nested skip was kept as top-level data");
}

// The limit of captureCurrentTag counts the text between the begin and end
// tags and not the end tag itself.
void captureLimitCountsContentOnly(const QString& dir) {
  const std::string content = "ab<c x='1'>d</c><e/>fg";
  const QString path = write(dir, "capture.tnz",
                             QByteArray("<root><big>") + content.c_str() +
                                 "</big><next>1</next></root>");
  const auto capture = [&path, &content](size_t limit, std::string& after) {
    TIStream is(filePath(path));
    std::string name;
    require(is.matchTag(name) && name == "root", "no root tag");
    require(is.matchTag(name) && name == "big", "no big tag");
    TIStream::VerbatimTag tag;
    const bool kept = is.captureCurrentTag(name, tag, limit);
    require(is.matchTag(after), "the stream does not go on after the tag");
    require(kept ? tag.content == content : tag.content.empty(),
            "the captured content is wrong");
    return kept;
  };
  std::string after;
  require(capture(content.size(), after) && after == "next",
          "content exactly at the limit was refused");
  require(capture(content.size() + 100, after) && after == "next",
          "content under the limit was refused");
  require(!capture(content.size() - 1, after) && after == "next",
          "content past the limit was kept");
}

struct Case {
  const char* name;
  void (*run)(const QString&);
};

const Case kCases[] = {
    {"top_level_tags_survive_a_save", topLevelTagsSurviveASave},
    {"tags_past_the_limit_are_reported", tagsPastTheLimitAreReported},
    {"skipped_nested_tags_are_recorded", skippedNestedTagsAreRecorded},
    {"capture_limit_counts_content_only", captureLimitCountsContentOnly}};

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  int failures = 0;
  try {
    QTemporaryDir storage;
    require(storage.isValid(), "cannot create a temporary directory");
    const QString stuff = QDir(storage.path()).filePath("stuff");
    require(
        QDir().mkpath(QDir(stuff).filePath("profiles/layouts/rooms/Default")),
        "cannot create the stuff directory");
    TEnv::setStuffDir(TFilePath(stuff.toStdWString()));
    Preferences::instance()->setValue(compressSceneFiles, false);
    for (const Case& c : kCases) {
      std::cout << "case " << c.name << std::endl;
      try {
        c.run(storage.path());
      } catch (const std::exception& error) {
        std::cerr << "FAIL " << c.name << ": " << error.what() << std::endl;
        ++failures;
      }
    }
  } catch (const std::exception& error) {
    std::cerr << "FAIL setup: " << error.what() << std::endl;
    ++failures;
  }
  std::cout << (failures ? "opaque_scene_data: FAILED"
                         : "opaque_scene_data: PASS")
            << std::endl;
  return failures ? 1 : 0;
}
