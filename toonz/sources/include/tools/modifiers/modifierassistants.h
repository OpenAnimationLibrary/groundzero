#pragma once

#ifndef MODIFIERASSISTANTS_INCLUDED
#define MODIFIERASSISTANTS_INCLUDED

// TnzTools includes
#include <tools/assistant.h>
#include <tools/inputmanager.h>

#include <memory>

#undef DVAPI
#undef DVVAR
#ifdef TNZTOOLS_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif


//===================================================================

//*****************************************************************************************
//    TModifierAssistants definition
//*****************************************************************************************

class TTool;

class DVAPI TModifierAssistants: public TInputModifier {
public:
  typedef TSubTrackHandler Handler;

  //! Where the modifier finds its guidelines, and how it sees a track on
  //! the screen when it has to choose between them.
  class DVAPI Source {
  public:
    virtual ~Source();
    virtual bool scanAssistants(
      const TPointD *positions,
      int positionsCount,
      TGuidelineList *outGuidelines,
      bool draw,
      bool enabledOnly,
      bool markEnabled,
      bool drawGuidelines ) const = 0;
    //! Returns false if tracks have no place on a screen: the first
    //! guideline found is then kept.
    virtual bool getTrackToScreen(TAffine &trackToScreen) const = 0;
  };

  //! The assistants of the scene a tool works in, seen through its viewer.
  class DVAPI ToolSource final: public Source {
    TTool *m_tool;
    bool m_vectorGuides = false;

  public:
    explicit ToolSource(TTool *tool): m_tool(tool) { }
    static std::shared_ptr<const ToolSource> forBrush(
        TTool *tool, bool assistants, bool vectorGuides,
        TInputModifier::List &replicators);
    TTool *vectorGuideTool() const { return m_vectorGuides ? m_tool : nullptr; }
    bool scanAssistants(
      const TPointD *positions,
      int positionsCount,
      TGuidelineList *outGuidelines,
      bool draw,
      bool enabledOnly,
      bool markEnabled,
      bool drawGuidelines ) const override;
    bool getTrackToScreen(TAffine &trackToScreen) const override;
  };

  //! Assistants given as drawings, and a given view. Nothing is drawn.
  class DVAPI FixedSource final: public Source {
  public:
    TAssistantSourceList sources;
    TAffine trackToScreen;
    bool scanAssistants(
      const TPointD *positions,
      int positionsCount,
      TGuidelineList *outGuidelines,
      bool draw,
      bool enabledOnly,
      bool markEnabled,
      bool drawGuidelines ) const override;
    bool getTrackToScreen(TAffine &trackToScreen) const override;
  };
  class DVAPI Interpolator: public TTrackInterpolator {
  public:
    const double magnetism;
    TGuidelineList guidelines;
    inline Interpolator(TTrack &track, double magnetism):
      TTrackInterpolator(track),
      magnetism(magnetism > 0 ? (magnetism < 1 ? magnetism : 1) : 0)
      { }
    TTrackPoint interpolate(double index) override;
  };

private:
  bool scanAssistants(
    const TPointD *positions,
    int positionsCount,
    TGuidelineList *outGuidelines,
    bool draw,
    bool enabledOnly,
    bool drawGuidelines ) const;
  bool getTrackToScreen(TAffine &trackToScreen) const;

public:
  double magnetism;
  double sensitiveLength;
  //! Without a source the modifier asks the tool of its handler.
  std::shared_ptr<const Source> source;

  explicit TModifierAssistants(double magnetism = 1);

  void modifyTrack(
    const TTrack &track,
    TTrackList &outTracks ) override;

  TRectD calcDrawBounds(const TTrackList &tracks, const THoverList &hovers) override;

   void drawTrack(const TTrack &track) override;
   void draw(const TTrackList &tracks, const THoverList &hovers) override;
};


#endif
