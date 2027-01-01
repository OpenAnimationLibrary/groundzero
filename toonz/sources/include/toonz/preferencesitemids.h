#ifndef PREFERENCESITEMIDS_H
#define PREFERENCESITEMIDS_H

enum PreferencesItemId {
  // General
  defaultViewerEnabled,
  rasterOptimizedMemory,
  startupPopupEnabled,
  undoMemorySize,
  taskchunksize,
  sceneNumberingEnabled,
  checkSceneBeforeRendering,
  watchFileSystemEnabled,
  fileBrowserFolderDoubleClick,
  projectRoot,
  customProjectRoot,
  pathAliasPriority,
  lazyLoadRooms,

  //----------
  // Interface
  CurrentStyleSheetName,
  additionalStyleSheet,
  iconTheme,
  pixelsOnly,
  oldUnits,
  oldCameraUnits,
  linearUnits,
  cameraUnits,
  CurrentRoomChoice,
  functionEditorToggle,
  moveCurrentFrameByClickCellArea,
  actualPixelViewOnSceneEditingMode,
  syncSceneAndLevelView,
  showRasterImagesDarkenBlendedInViewer,
  gpuCompositingInViewer,
  colourOverrideInViewer,
  iconSize,
  viewShrink,
  viewStep,
  viewerZoomCenter,
  CurrentLanguageName,
  interfaceFont,
  interfaceFontStyle,
  colorCalibrationEnabled,
  colorCalibrationLutPaths,
  showIconsInMenu,
  showRoomBindButtons,
  customHelpLink,
  displayIn30bit,
  viewerIndicatorEnabled,
  restoreViewerViewFromLastSession,
  togglePanelWithShortcut,
  RestoreStyleEditorTab,
  EnablePaletteKeyColorSpaceInterpolation,

  //----------
  // Visualization
  show0ThickLines,
  showHideLineStrokes,
  regionAntialias,
  rasterizeAntialias,

  //----------
  // Loading
  importPolicy,
  renamePolicy,
  convertPolicy,
  autoExposeEnabled,
  subsceneFolderEnabled,
  removeSceneNumberFromLoadedLevelName,
  IgnoreImageDpi,
  rasterLevelCachingBehavior,
  // initialLoadTlvCachingBehavior, // deprecated
  columnIconLoadingPolicy,
  levelFormats,  // need to be handle separately
  autoRemoveUnusedLevels,

  //----------
  // Saving
  autosaveEnabled,
  autosavePeriod,
  autosaveSceneEnabled,
  autosaveOtherFilesEnabled,
  autosaveToRecoveryFolder,
  replaceAfterSaveLevelAs,
  backupEnabled,
  backupKeepCount,
  compressSceneFiles,
  rasterBackgroundColor,
  resetUndoOnSavingLevel,

  //----------
  // Import / Export
  ffmpegPath,
  pdfRendererPath,
  otlutPath,
  ffmpegTimeout,
  fastRenderPath,
  tcomposerPath,
  ffmpegMultiThread,
  quickTimeBackend,
  rhubarbPath,
  rhubarbTimeout,

  //----------
  // Drawing
  DefRasterFormat,
  // scanLevelType,// deprecated
  DefLevelType,
  DefAssistantType,
  newLevelSizeToCameraSizeEnabled,
  DefLevelWidth,
  DefLevelHeight,
  DefLevelDpi,
  // AutocreationType,// deprecated
  EnableAutocreation,
  NumberingSystem,
  EnableAutoStretch,
  EnableCreationInHoldCells,
  EnableAutoRenumber,
  vectorSnappingTarget,
  saveUnpaintedInCleanup,
  minimizeSaveboxAfterEditing,
  useNumpadForSwitchingStyles,
  downArrowInLevelStripCreatesNewFrame,
  keepFillOnVectorSimplify,
  useHigherDpiOnVectorSimplify,

  //----------
  // Tools
  // dropdownShortcutsCycleOptions, // removed
  FillOnlysavebox,
  DefRegionWithPaint,
  ReferFillPrevailing,
  multiLayerStylePickerEnabled,
  cursorBrushType,
  cursorBrushStyle,
  cursorOutlineEnabled,
  levelBasedToolsDisplay,
  useCtrlAltToResizeBrush,
  useStrokeEndCursor,
  clickTwiceToCreateArcs,
  tempToolSwitchTimer,
  compressInputEvents,
  animateToolHandleSize,
  animateToolColor,
  defaultStartupTool,
  defaultNewSceneTool,

  //----------
  // Xsheet
  xsheetLayoutPreference,
  xsheetStep,
  xsheetAutopanEnabled,
  alwaysDragFrameCell,
  DragCellsBehaviour,
  deleteCommandBehavior,
  pasteCellsBehavior,
  ignoreAlphaonColumn1Enabled,
  showKeyframesOnXsheetCellArea,
  showXsheetCameraColumn,
  useArrowKeyToShiftCellSelection,
  cellInputMethod,
  shortcutCommandsWhileRenamingCellEnabled,
  showXSheetToolbar,
  showXsheetBreadcrumbs,
  expandFunctionHeader,
  showColumnNumbers,
  unifyColumnVisibilityToggles,
  showColumnGroupStrips,
  parentColorsInXsheetColumn,
  highlightLineEverySecond,
  syncLevelRenumberWithXsheet,
  currentTimelineEnabled,
  currentColumnColor,
  customCurrentCellColorEnabled,
  currentCellColor,
  customCurrentColumnOutlineColorEnabled,
  currentColumnOutlineColor,
  levelNameDisplayType,
  showFrameNumberWithLetters,
  linkColumnNameWithLevel,

  //----------
  // Animation
  keyframeType,
  animationStep,
  modifyExpressionOnMovingReferences,

  //----------
  // Preview
  blanksCount,
  blankColor,
  rewindAfterPlayback,
  previewAlwaysOpenNewFlip,
  fitToFlipbookWhenPreview,
  generatedMovieViewEnabled,
  renderFrameOnMultipleThreads,
  shortPlayFrameCount,

  //----------
  // Onion Skin
  onionSkinEnabled,
  onionPaperThickness,
  backOnionColor,
  frontOnionColor,
  onionInksOnly,
  onionSkinDuringPlayback,
  lightTableOpacity,
  useOnionColorsForShiftAndTraceGhosts,
  animatedGuidedDrawing,

  //----------
  // Colors
  viewerBGColor,
  tableColor,
  previewBGColor,
  cameraMaskCustomColor,
  cameraMaskColor,
  levelEditorBoxColor,
  chessboardColor1,
  chessboardColor2,
  transpCheckInkOnWhite,
  transpCheckInkOnBlack,
  transpCheckPaint,
  inkCheckColor,
  ink1CheckColor,
  paintCheckColor,

  //----------
  // Version Control
  SVNEnabled,
  automaticSVNFolderRefreshEnabled,
  latestVersionCheckEnabled,

  //----------
  // Touch / Tablet Settings
  // TounchGestureControl // Touch Gesture is a checkable command and not in
  // preferences.ini
  winInkEnabled,
  // This option will be shown & available only when WITH_WINTAB is defined
  useQtNativeWinInk,

  //----------
  // Others (not appeared in the popup)
  saveBeforeRendering,
  // Shortcut popup settings
  shortcutPreset,
  // Viewer context menu
  guidedDrawingType,
  guidedAutoInbetween,
  guidedInterpolationType,
  // OSX shared memory settings
  shmmax,
  shmseg,
  shmall,
  shmmni,
  //- obsoleted / unused members
  // interfaceFontWeight,
  // autoCreateEnabled,
  // animationSheetEnabled,
  // askForOverrideRender,
  // textureSize, // set to 0
  // LineTestFpsCapture,
  // guidedDrawingType,

  // Tape Tool confirmation (stored only; no Preferences popup control)
  tapeToolFillRiskPolicy,

  // Related application launchers (Preferences > Addons)
  ztorycExecutablePath,
  ot3dExecutablePath,

  // External-program effects (Preferences > Preview/Render), off by default
  runExternalEffectPrograms,

  useThemeLevelColors,
  levelColorVector,
  levelColorToonzRaster,
  levelColorRaster,
  levelColorSvg,
  levelColorAm,
  levelColorGlb,
  levelColorScan,
  levelColorChild,
  levelColorMesh,
  levelColorPalette,
  levelColorMeta,
  levelColorFx,
  levelColorSound,
  levelColorNote,

  xsheetHoverFramePreviewEnabled,
  jxlPath,
  jxlTimeout,
  jxlExperimental,
  PreferencesItemCount
};

#endif
