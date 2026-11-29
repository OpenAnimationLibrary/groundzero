#pragma once

#ifndef TRACKERPOPUP_H
#define TRACKERPOPUP_H

#include <QWidget>
#include <QThread>

#include <map>
#include <memory>
#include <vector>

#include "tlevel.h"

#include "toonzqt/dvdialog.h"

#include "toonz/hook.h"
#include "toonz/txshsimplelevel.h"

// per il tracker
#include "dummyprocessor.h"
// tracker.lib
#include "ObjectTracker.h"

// forward declaration
class Tracker;
class MyThread;
class QComboBox;
class QPushButton;
class QLabel;
class QSlider;
class TXshSimpleLevel;

// forward declaration
namespace DVGui {
class DoubleField;
class IntField;
// class LineEdit;
class CheckBox;
}  // namespace DVGui

//=============================================================================
// TrackerPopup
//-----------------------------------------------------------------------------

//! La classe si occupa di visualizzare il popup "convert-To-Vector Settings".
/*!Consente di cambiare modalita' di vettorizzazione e quindi in funzione
   di questa di cambiare i parametri da settare.*/

class TrackerPopup final : public DVGui::Dialog {
  Q_OBJECT

  DVGui::DoubleField *m_threshold;
  DVGui::DoubleField *m_sensitivity;
  DVGui::CheckBox *m_variationWindow;
  /*DVGui::LineEdit*    m_frameStart;
  DVGui::LineEdit*    m_frameEnd;*/
  QPushButton *m_trackBtn;
  DVGui::IntField *m_from;
  DVGui::IntField *m_to;

public:
  TrackerPopup(QWidget *parent = 0, Qt::WindowFlags flags = Qt::Tool);

  bool apply();

private:
  // Ends the run in progress: its thread, tracker and progress dialog.
  void endRun();

  DVGui::ProgressDialog *m_progress = nullptr;
  MyThread *m_myThread              = nullptr;
  Tracker *m_tracker                = nullptr;
  int m_progressBarIndex            = 0;
  bool m_stoppedProcess             = false;

public slots:
  //! Se la vettorializzazione e' andata a buon fine chiude il popup.
  void onTrack();
  //! Inizia il tracking in un nuovo thread
  void startNewThread();
  //! Ferma il processo di tracking dopo il frame corrente
  void stopProcessing();
};

//=============================================================================
// Tracker
//-----------------------------------------------------------------------------

class Tracker {
  float m_threshold;
  float m_sensitivity;
  int m_manageOcclusion;
  int m_variationWindow;
  int m_indexFrameStart;
  int m_framesNumber;
  short m_trackerCount = 0;
  std::unique_ptr<int[]> m_numstart;
  // TLevel::Iterator m_currentFrameIt;
  int m_currentFrame;
  int m_num;

  short m_oldObjectId;
  short m_numobjactive;
  int m_trackerRegionIndex;
  TPointD m_rasterOrigin;

  CObjectTracker *m_pObjectTracker[30] = {};

  TRaster32P m_raster_prev;
  TRaster32P m_raster;
  TRaster32P *m_raster_template = nullptr;
  TrackerObjectsSet *m_trackerObjectsSet;
  DummyProcessor *m_processor;

  TLevelP m_level;
  TAffine m_affine;

  // The tracking thread only matches: it leaves its results here, and the
  // application thread rasterizes the frames (vector frames need an offscreen
  // GL context) and writes the hooks.
  struct PendingKey {
    int objectId;
    int hookIndex;
    TFrameId fid;
    TPointD pos;
  };
  std::vector<PendingKey> m_pendingKeys;
  std::map<int, int> m_hooksPerObject;  // object id -> its hook count
  TFrameId m_currentFid;
  TXshLevelP m_xshLevel;
  HookSet m_hooksBefore;
  bool m_keysWritten = false;

public:
  Tracker(double threshold, double sensitivity, int manageOcclusion,
          int variationWindow, int frameStart, int framesNumber);
  ~Tracker();
  // Application thread: rasterizes the next frame to track. Returns false
  // (see getLastError()) if the frame cannot be loaded.
  bool loadNextFrame();
  // Tracking thread: matches the frame loadNextFrame() prepared.
  bool trackCurrentFrame();
  // Application thread: writes the keys the last frame produced into the
  // level's hooks.
  void applyTrackedKeys();
  // Application thread: ends the run. One undo takes back every key written
  // since the run began, and the scene is marked as changed.
  void finish();
  int getFramesNumber() { return m_framesNumber; }
  int getStartFrameIndex() { return m_indexFrameStart; }
  QString getLastError() { return getErrorMessage(m_lastErrorCode); }

private:
  // Inizializzazione Variabili
  // ritorna true se è tutto ok
  bool setup();
  int m_lastErrorCode;
  // Restituisce il messaggio di errore dal codice di errore che viene dato dal
  // metodo apply()
  QString getErrorMessage(int errorCode);
};

class MyThread final : public QThread {
  Tracker *m_tracker;

public:
  MyThread(Tracker *tracker);
  void run() override;
};

#endif  // TRACKERPOPUP_H
