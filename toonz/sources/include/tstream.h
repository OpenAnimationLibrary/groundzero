#pragma once

#ifndef TSTREAM_H
#define TSTREAM_H

#include <memory>
#include <utility>
#include <map>
#include <string>
#include <vector>

// TnzCore includes
#include "tpixel.h"

// Qt includes
#ifndef TNZCORE_LIGHT
#include <QString>
#endif

#undef DVAPI
#undef DVVAR
#ifdef TSTREAM_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

//===================================================================

//    Forward declarations

class TPersist;
class TFilePath;

// use using instead of typedef
using VersionNumber =
    std::pair<int, int>;  //!< Integer pair storing the major and minor
                          //!  application version numbers.

//===================================================================

/*!
  \brief Toonz's XML-like \a input file parser.

  This class is Toonz's standard \a input parser for simple XML files.
  It is specifically designed to interact with object types derived
  from the TPersist base class.
*/

class DVAPI TIStream {
  class Imp;
  std::unique_ptr<Imp> m_imp;

public:
  /*!
\warning  Stream construction <I> may throw </I> on files \b compressed using
        TOStream 's compression.

\warning  Even if construction does not throw, the stream could still be
        constructed with an invalid status. Remember to check the stream
        status using operator bool().
*/
  TIStream(const TFilePath &is);  //!< Opens the document at the specified path
  ~TIStream();                    //!< Destroys the stream

  // Add move operations
  TIStream(TIStream &&other) noexcept;
  TIStream &operator=(TIStream &&other) noexcept;

  // Explicit bool conversion
  explicit operator bool()
      const;  //!< Returns whether the stream has a valid status.

  TIStream &operator>>(int &v);           //!< Reads an integer from the stream
  TIStream &operator>>(double &v);        //!< Reads a double from the stream
  TIStream &operator>>(std::string &v);   //!< Reads a string from the stream
  TIStream &operator>>(std::wstring &v);  //!< Reads a wstring from the stream
  TIStream &operator>>(TFilePath &v);     //!< Reads a TFilePath from the stream
  TIStream &operator>>(TPixel32 &v);      //!< Reads a TPixel32 from the stream
  TIStream &operator>>(TPixel64 &v);      //!< Reads a TPixel64 from the stream

#ifndef TNZCORE_LIGHT
  TIStream &operator>>(QString &v);  //!< Reads a QString from the stream
#endif

  /*! \detail
This function dispatches the loading process to the derived class'
reimplementation of the TPersist::loadData() function.

\note Unlike operator>>(TPersist*&), this function \a requires that
    the passed object is of the \b correct type to read the current tag.
*/
  TIStream &operator>>(
      TPersist &v);  //!< Reads a TPersist derived object data from the stream.
  TIStream &operator>>(TPersist *&v);  //!< \a Allocates and reads a TPersist
                                       //! derived object data from the stream.
  //!  \sa operator>>(TPersist&)

  //!  \deprecated Use string extraction operators instead
  std::string
  getString();  //!< Returns the stream content as a string, up to the next tag.

  //!  \deprecated Use matchEndTag() instead
  bool eos();  //!< \brief Returns \e true in case of end of string (a
               //! StreamTag::EndTag
  //!  is encountered or the string is empty).

  /*!
\param      tagName Output name of a matched tag.
\return     Whether a tag was found.
*/
  bool matchTag(
      std::string &tagName);  //!< Attempts matching a tag and returns its name.

  //! \return   Whether an end tag was found.
  bool matchEndTag();  //!< Attempts matching a StreamTag::EndTag.

  /*!
\brief Attempts retrieval of the value associated with the
     specified tag attribute in current tag.

\param paramName  Tag attribute name.
\param value      Output value of the attribute.
\return           Whether the tag attribute was found.
*/
  bool getTagParam(std::string paramName, std::string &value);
  bool getTagParam(std::string paramName, int &value);

  bool isBeginEndTag();  //!< Returns whether current tag is of type
                         //! StreamTag::BeginEndTag.

  //! \deprecated Use matchTag() instead
  bool openChild(std::string &tagName);
  //! \deprecated Use matchEndTag() instead
  void closeChild();

  //! \deprecated
  bool match(char c) const;

  std::string getTagAttribute(std::string name) const;

  TFilePath getFilePath();  //!< Returns the stream's path (i.e. the opened
                            //! filename associated to the input stream).
  //! \deprecated
  TFilePath getRepositoryPath();

  int getLine()
      const;  //!< Returns the line number of the stream <TT><B>+1</B></TT>.
              //!  \warning I've not idea why the +1, though.

  VersionNumber getVersion()
      const;  //!< Returns the currently stored version of the opened document.
              //!  \sa setVersion()

  void setVersion(const VersionNumber &version);  //!< Sets the currently
                                                  //! stored version of the
  //! opened document.
  //!  \sa getVersion()
  /*!
\note After skipping the tag content, the stream is positioned immediately
    after the end tag.
*/
  void skipCurrentTag();  //!< Ignores the content of currently opened
                          //! tag up to its end. The tag's path is recorded in
                          //! skippedTags().

  //! The tag skipped by skipCurrentTag() or captureCurrentTag(), written as
  //! its path from the root tag ("tnz/xsheet/pegbars/pegbar/x"), once each in
  //! the order they were met. At most maxSkippedTags paths are recorded;
  //! skippedTagCount() counts every skip.
  static constexpr size_t maxSkippedTags = 256;
  const std::vector<std::string> &skippedTags() const;
  size_t skippedTagCount() const;
  //! Records the tag opened last as skipped, for a loader that reads past an
  //! unknown tag's content itself instead of calling skipCurrentTag().
  void noteSkippedTag();

  //! A tag read verbatim: its attributes, and the text between its begin and
  //! end tags exactly as the file holds it.
  struct VerbatimTag {
    std::string name;
    std::map<std::string, std::string> attributes;
    std::string content;
    bool selfClosing = false;
  };

  /*!
Reads the currently opened tag as skipCurrentTag() skips it and keeps it in
\b tag, so TOStream::writeVerbatimTag() can write it back unchanged.
\param limit  The most content bytes to keep.
\return       \e false when the content is longer than \b limit: nothing is
              kept, and the tag is skipped and recorded in skippedTags().
\note After the call, the stream is positioned immediately after the end tag.
*/
  bool captureCurrentTag(const std::string &name, VerbatimTag &tag,
                         size_t limit);

  std::string getCurrentTagName();

private:
  // Delete copy operations instead of declaring without implementation
  TIStream(const TIStream &)            = delete;
  TIStream &operator=(const TIStream &) = delete;
};

//-------------------------------------------------------------------

// Fix memory leak in template function
template <class T>
TIStream &operator>>(TIStream &is, T *&v) {
  TPersist *persist = nullptr;
  is >> persist;

  // Use unique_ptr for automatic cleanup if cast fails
  std::unique_ptr<TPersist> persistGuard(persist);

  if (persistGuard) {
    v = dynamic_cast<T *>(persistGuard.get());
    if (v) {
      // Cast succeeded, release ownership
      persistGuard.release();
    } else {
      // Cast failed, unique_ptr will automatically delete
      v = nullptr;
    }
  } else {
    v = nullptr;
  }

  return is;
}

//===================================================================

/*!
  \brief Toonz's XML-like \a output file parser.

  This class is Toonz's standard \a output parser for simple XML files.
  It is specifically designed to interact with object types derived
  from the TPersist base class.
*/

class DVAPI TOStream {
  class Imp;
  std::shared_ptr<Imp> m_imp;

public:
  /*!
\param fp           Output file path
\param compressed   Enables compression of the whole file

\note     Stream construction <I> does not throw </I>. However, the stream
        status could be invalid. Remember to check the stream validity using
        operator bool().

\note     A compressed file is an LZ4 frame behind a 16 byte header: the
        "TABc" magic, a byte order mark (0x0A0B0C0D) and the decompressed
        and compressed sizes (32 bit each). Nothing is written until the
        stream is destroyed, and a failure then is silent: check that the
        file starts with "TABc" afterwards. TIStream reads it transparently.
        Scenes use it when the "Compress Scene Files" preference is set.
*/
  TOStream(const TFilePath &fp,
           bool compressed = false);  //!< Opens the specified file for write
  ~TOStream();  //!< Closes the file and destroys the stream

  TOStream(TOStream &&other);
  TOStream &operator=(TOStream &&other);

  // Explicit bool conversion
  explicit operator bool()
      const;  //!< Returns whether the stream has a valid status.

  // Opt into lossless finite-double text for a scoped serialization operation.
  // Child streams share this mode. Returns the previous mode for restoration.
  bool setFullPrecision(bool enabled);

  TOStream &operator<<(int v);           //!< Writes an int to the stream.
  TOStream &operator<<(double v);        //!< Writes a double to the stream.
  TOStream &operator<<(std::string v);   //!< Writes a string to the stream.
  TOStream &operator<<(std::wstring v);  //!< Writes a wstring to the stream.
  TOStream &operator<<(
      const TFilePath &v);  //!< Writes a TFilePath to the stream.
  TOStream &operator<<(
      const TPixel32 &v);  //!< Writes a TPixel32 to the stream.
  TOStream &operator<<(
      const TPixel64 &v);  //!< Writes a TPixel64 to the stream.

#ifndef TNZCORE_LIGHT
  TOStream &operator<<(QString v);  //!< Writes a QString to the stream.
#endif

  //! \deprecated Use operator<<(TPersist&) instead
  TOStream &operator<<(TPersist *v);

  TOStream &operator<<(TPersist &v);  //!< Saves data to the stream according
  //!  to the reimplemented TPersist::saveData.

  //! \deprecated Use openChild(string) instead
  TOStream child(std::string tagName);

  /*!
Writes a tag read by TIStream::captureCurrentTag(): its attributes and its
content exactly as they were read, inside a begin and an end tag.
*/
  void writeVerbatimTag(const std::string &name,
                        const std::map<std::string, std::string> &attributes,
                        const std::string &content, bool selfClosing);

  void openChild(std::string tagName);
  void openChild(std::string tagName,
                 const std::map<std::string, std::string> &attributes);
  void openCloseChild(std::string tagName,
                      const std::map<std::string, std::string> &attributes);

  void closeChild();  //!< Closes current tag, writing </currentTagName> to the
                      //! stream.

  void cr();  //!< Writes carriage return to the stream.

  void tab(int dt);  //!< Adjusts indentation.

  TFilePath getFilePath();  //!< Returns the file path of the file associated to
                            //! this output stream.
  //! \deprecated
  TFilePath getRepositoryPath();

  /*! \detail
This function is similar to operator bool(), but \b flushes the stream before
checking the status.

\return   Whether the stream is in a good state (no fails in writing to).
*/
  bool checkStatus() const;  //!< \b Flushes the stream and checks its validity.

  std::string getCurrentTagName();

private:
  // Keep deprecated constructor private
  explicit TOStream(std::shared_ptr<Imp> imp);

  // Not copyable
  TOStream(const TOStream &)            = delete;
  TOStream &operator=(const TOStream &) = delete;
};

#endif  // TSTREAM_H
