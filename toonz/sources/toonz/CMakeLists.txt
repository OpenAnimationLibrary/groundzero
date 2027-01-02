set(VERSION 1.8)

set(MOC_HEADERS
    languagemanager.h
    commandpalette.h
    widgetinspector.h
    themeapplication.h
    externalapplications.h
    nativediagnostics.h
    diagnosticssettingswidget.h
    cadmiumruntime.h
    cadmiumpopup.h
    cadmiumsettingswidget.h
    cadmiuminstaller.h
    cadmiumreviewview.h
    addfilmstripframespopup.h
    adjustlevelspopup.h
    adjustthicknesspopup.h
    antialiaspopup.h
    audiorecordingpopup.h
    autoinputcellnumberpopup.h
    autosaverecovery.h
    batches.h
    batchserversviewer.h
    binarizepopup.h
    fillholespopup.h
    boardsettingspopup.h
    brightnessandcontrastpopup.h
    cachefxcommand.h
    camerasettingspopup.h
    canvassizepopup.h
    castviewer.h
    cleanuppaletteviewer.h
    cleanuppopup.h
    cleanuppreview.h
    cleanupsettingsmodel.h
    cleanupsettingspane.h
    cleanupsettingspopup.h
    cleanupswatch.h
    colormodelbehaviorpopup.h
    colormodelviewer.h
    comboviewerpane.h
    commandbar.h
    commandbarpopup.h
    convertpopup.h
    crashhandler.h
    duplicatepopup.h
    dvdirtreeview.h
    dvitemview.h
    dvwidgets.h
    exportlevelpopup.h
    exportalllevelspopup.h
    exportpanel.h
    exportscenepopup.h
    filebrowser.h
    filebrowsermodel.h
    filebrowserpopup.h
    filmstrip.h
    flipbook.h
    formatsettingspopups.h
    frameheadgadget.h
    fxparameditorpopup.h
    histogrampopup.h
    historypane.h
    liveautomationpanel.h
    hybridsceneviewer.h
    imageviewer.h
    layerfooterpanel.h
    layerheaderpanel.h
    levelcreatepopup.h
    levelsettingspopup.h
    levelsettingsundo.h
    linesfadepopup.h
    lipsyncpopup.h
    autolipsyncpopup.h
    loadfolderpopup.h
    locatorpopup.h
    magpiefileimportpopup.h
    mainwindow.h
    matchline.h
    menubar.h
    menubarpopup.h
    meshifypopup.h
    messagepanel.h
    ocaio.h
    onionskinmaskgui.h
    outputsettingspopup.h
    overwritepopup.h
    pane.h
    pltgizmopopup.h
    pluginmanagerpopup.h
    preferencespopup.h
    previewer.h
    previewfxmanager.h
    projectpopup.h
    psdsettingspopup.h
    reframepopup.h
    renumberpopup.h
    ruler.h
    savepresetpopup.h
    scanpopup.h
    scenebrowser.h
    scenesettingspopup.h
    scenecheckpane.h
    liverendercontroller.h
    sceneviewer.h
    sceneviewercontextmenu.h
    scriptconsolepanel.h
    brushpresetpanel.h
    toolpropertiespanel.h
    separatecolorspopup.h
    separatecolorsswatch.h
    shortcutpopup.h
    soundtrackexport.h
    startuppopup.h
    styleshortcutswitchablepanel.h
    svncleanupdialog.h
    svncommitdialog.h
    svndeletedialog.h
    svnlockdialog.h
    svnlockframerangedialog.h
    svnpurgedialog.h
    svnrevertdialog.h
    svnupdateandlockdialog.h
    svnupdatedialog.h
    tapp.h
    tasksviewer.h
    testpanel.h
    timestretchpopup.h
    toolbar.h
    tpanels.h
    trackerpopup.h
    alignmentpane.h
    posespane.h
    referencepanel.h
    purerefboard.h
    drawingsubstitutionpane.h
    substitutionsliderpane.h
    storyboardpane.h
    storyboardtimingcore.h
    mastercontrollerspane.h
    offsetlayerspane.h
    artlayermanagerpane.h
    spacingchartpane.h
    motionpresetspane.h
    riglibrarypane.h
    symbolspane.h
    vectorguideddrawingpane.h
    vectorizerpopup.h
    vectorizerswatch.h
    versioncontrol.h
    versioncontrolxmlwriter.h
    versioncontroltimeline.h
    versioncontrolwidget.h
    viewerpane.h
    xshcellviewer.h
    xshcolumnviewer.h
    xsheetviewer.h
    xshnoteviewer.h
    xshrowviewer.h
    xshtoolbar.h
    xdtsimportpopup.h
    expressionreferencemanager.h
    tooloptionsshortcutinvoker.h
    exportxsheetpdf.h
    custompanelmanager.h
    toolpresetcommandmanager.h
    custompaneleditorpopup.h
    convertfolderpopup.h
    exportcameratrackpopup.h
    exportlayeredpsdpopup.h
)

if(PLATFORM EQUAL 64)
    set(MOC_HEADERS
        ${MOC_HEADERS}
        ../stopmotion/stopmotion.h
        ../stopmotion/stopmotioncontroller.h
        ../stopmotion/webcam.h
        ../stopmotion/jpgconverter.h
        ../stopmotion/canon.h
        ../stopmotion/stopmotionserial.h
        ../stopmotion/stopmotionlight.h
        cameracapturelevelcontrol.h
        penciltestpopup.h
        navtageditorpopup.h
        xshbreadcrumbs.h
    )
else()
    set(MOC_HEADERS
        ${MOC_HEADERS}
        cameracapturelevelcontrol_qt.h
        penciltestpopup_qt.h
        navtageditorpopup.h
        xshbreadcrumbs.h
    )
endif()

if(WITH_PYTHON)
    set(MOC_HEADERS ${MOC_HEADERS} pythonconsolepanel.h)
endif()

set(HEADERS
    productionarchive.h
    automation.h
    automation_animation.h
    automation_expression.h
    automation_expression_graph.h
    automation_expression_scan.h
    automation_animation_keys.h
    automation_animation_targets.h
    automation_build_identity.h
    automation_helper_launch.h
    automation_sandbox.h
    automation_configured_program.h
    automation_jobs.h
    automation_journal.h
    automation_journal_stubs.h
    automation_fx_parameter_kinds.h
    automation_fx_kinds_titles.h
    automation_fx_profile.h
    automation_fx_profile_types.h
    automation_fx_journal.h
    automation_fx_parameter.h
    automation_live_drawing.h
    automation_live_fx.h
    automation_live_recovery.h
    automation_path.h
    automation_audio.h
    automation_audio_decode.h
    automation_audio_job.h
    automation_render_audio.h
    automation_remap.h
    automation_timeline_retime.h
    automation_timing_planner.h
    automation_rig.h
    automation_pose.h
    automation_cast.h
    automation_inbetween.h
    automation_morph_hints.h
    automation_retarget.h
    automation_ik.h
    automation_rig_bake.h
    automation_rig_controls.h
    automation_deformer.h
    automation_plastic.h
    automation_object.h
    automation_hook.h
    automation_tracker.h
    automation_storyboard.h
    automation_subxsheet.h
    automation_annotations.h
    automation_notes.h
    automation_lipsync.h
    automation_recovery.h
    automation_media_cache.h
    automation_drawing_analysis.h
    automation_cleanup.h
    automation_bake_report.h
    automation_consequences.h
    automation_conversion.h
    automation_svg.h
    automation_drawing_common.h
    automation_drawing_digest.h
    automation_drawing_inspection.h
    automation_meta.h
    automation_meta_model.h
    automation_vector_groups.h
    automation_vector_roles.h
    automation_vector_opacity.h
    automation_brush.h
    automation_brush_engine.h
    automation_brush_common.h
    automation_brush_preset.h
    automation_vector_regions.h
    automation_vector_geometry.h
    automation_vector_fill.h
    automation_dispatch.h
    automation_effects.h
    automation_grants.h
    automation_containment.h
    automation_ownership.h
    automation_resource_store.h
    automation_process.h
    automation_files.h
    automation_package.h
    automation_import.h
    automation_kept_opaque.h
    automation_production.h
    automation_root_publish.h
    automation_delivery.h
    automation_export.h
    automation_scene_check.h
    automation_assistance.h
    automation_neural.h
    automation_macro.h
    automation_text.h
    automation_palette_types.h
    automation_style_keys.h
    automation_gradient.h
    automation_shared.h
    automation_palette_links.h
    automation_studio_write.h
    automation_color_model.h
    automation_shared_parse.h
    automation_media_decode.h
    automation_projects.h
    automation_activity.h
    automation_shutdown.h
    automation_stderr_bound.h
    automation_scene_host.h
    automation_scene_shared.h
    automation_cells.h
    automation_cell_retime.h
    automation_intake.h
    automation_intake_snapshot.h
    automation_level_lifecycle.h
    automation_sheet_record.h
    automation_runtime.h
    activechecks.h
    batchtaskexecution.h
    cadmiumtypes.h
    cadmiumsource.h
    cadmiumcolor.h
    cadmiumconsensus.h
    cadmiumregeneration.h
    cadmiumsession.h
    cadmiumdestination.h
    ${MOC_HEADERS}
    amactionmenu.h
    functioneditortracks.h
    vectoractionmenu.h
    functioneditorvectoraction.h
    celldata.h
    shapetweencommand.h
    cellkeyframedata.h
    cellkeyframeselection.h
    cellselection.h
    columncommand.h
    columncoloreffectpopup.h
    columnselection.h
    customhelplink.h
    splashimage.h
    splashsettings.h
    curveio.h
    drawingdata.h
    drawingsubstitutionundo.h
    exportlevelcommand.h
    filedata.h
    fileselection.h
    filmstripcommand.h
    filmstripselection.h
    floatingpanelcommand.h
    history.h
    iocommand.h
    keyframedata.h
    keyframemover.h
    keyframeselection.h
    kis_tablet_support_win8.h
    menubarcommandids.h
    moviegenerator.h
    moviesoundrange.h
    scanlist.h
    sceneviewerevents.h
    selectionutils.h
    subcameramanager.h
    subscenecommand.h
    symbolcommand.h
    distributecommand.h
    distributeutil.h
    librarycommand.h
    tfarmstuff.h
    versioncontrolgui.h
    versioncontrolxmlreader.h
    viewerdraw.h
    aspectguides.h
    pegbarguides.h
    motionarcs.h
    viewerpopup.h
    xshcellmover.h
    xsheetdragtool.h
    castselection.h
    ../include/cellposition.h
    ../include/orientation.h
    ../include/saveloadqsettings.h
    xdtsio.h
    sxfio.h
    levelcommand.h
    spineexport.h
    textureatlasexport.h
# Tracker file
    ObjectTracker.h
    dummyprocessor.h
    metnum.h
    processor.h
    predict3d.h
    tvpjson_io.h
)

set(SOURCES
    automation.cpp
    automation_context.cpp
    automation_containment.cpp
    automation_ownership.cpp
    automation_process.cpp
    automation_files.cpp
    automation_error.cpp
    automation_dispatch.cpp
    automation_effects.cpp
    automation_grants.cpp
    automation_animation.cpp
    automation_animation_keys.cpp
    automation_animation_targets.cpp
    automation_expression.cpp
    automation_expression_edits.cpp
    automation_curve_data.cpp
    automation_resource_store.cpp
    automation_resources.cpp
    automation_fx_family_colour.cpp
    automation_fx_color.cpp
    automation_fx_family_procedures.cpp
    automation_fx_seexpr.cpp
    automation_expression_failure.cpp
    automation_expression_graph.cpp
    automation_expression_scan.cpp
    automation_expression_tools.cpp
    automation_path.cpp
    automation_audio.cpp
    automation_audio_format.cpp
    automation_audio_gain.cpp
    automation_audio_decode.cpp
    automation_audio_job.cpp
    automation_remap.cpp
    automation_timeline_retime.cpp
    automation_timing_planner.cpp
    automation_rig.cpp
    automation_ik.cpp
    automation_pins.cpp
    automation_pose.cpp
    automation_cast.cpp
    automation_cast_collection.cpp
    automation_cast_removal.cpp
    automation_reference.cpp
    automation_cast_consolidate.cpp
    automation_cast_relink.cpp
    automation_cast_local.cpp
    automation_inbetween.cpp
    automation_morph_hints.cpp
    automation_retarget.cpp
    automation_rig_bake.cpp
    automation_rig_controls.cpp
    automation_deformer.cpp
    automation_deformer_weights.cpp
    automation_plastic.cpp
    automation_plastic_channels.cpp
    automation_plastic_mesh.cpp
    automation_plastic_skeleton.cpp
    automation_object.cpp
    automation_world.cpp
    automation_hook.cpp
    automation_tracker.cpp
    automation_tracker_job.cpp
    automation_storyboard.cpp
    automation_storyboard_move.cpp
    automation_subxsheet.cpp
    automation_annotations.cpp
    automation_notes.cpp
    automation_subxsheet_admission.cpp
    automation_subxsheet_clone.cpp
    automation_subxsheet_export.cpp
    automation_subxsheet_structure.cpp
    automation_subxsheet_explode.cpp
    automation_subxsheet_nest.cpp
    automation_subxsheet_scope.cpp
    automation_lipsync.cpp
    automation_recovery.cpp
    automation_media_cache.cpp
    automation_lipsync_job.cpp
    automation_drawing_analysis.cpp
    automation_cleanup.cpp
    automation_bake_report.cpp
    automation_consequences.cpp
    automation_conversion.cpp
    automation_conversion_helper.cpp
    automation_svg.cpp
    automation_drawing_common.cpp
    automation_drawing_digest.cpp
    automation_drawing_inspection.cpp
    automation_meta.cpp
    automation_meta_model.cpp
    automation_drawing_renumber.cpp
    automation_palette.cpp
    automation_palette_types.cpp
    automation_palette_styles.cpp
    automation_palette_textures.cpp
    automation_palette_remap.cpp
    automation_style_keys.cpp
    automation_gradient.cpp
    automation_raster.cpp
    automation_brush.cpp
    automation_brush_vector.cpp
    automation_brush_common.cpp
    automation_brush_erase.cpp
    automation_brush_raster.cpp
    automation_brush_assistance.cpp
    automation_brush_range.cpp
    automation_brush_preset.cpp
    automation_brush_resource.cpp
    automation_brush_apply.cpp
    automation_brush_import.cpp
    automation_vector_edit.cpp
    automation_vector_fill.cpp
    automation_vector_groups.cpp
    automation_vector_roles.cpp
    automation_vector_opacity.cpp
    automation_vector_regions.cpp
    automation_vector_geometry.cpp
    automation_vector_selection.cpp
    automation_vector_transform.cpp
    automation_scene.cpp
    automation_scene_shared.cpp
    automation_sheet_record.cpp
    automation_camera.cpp
    automation_levels.cpp
    automation_level_lifecycle.cpp
    automation_columns.cpp
    automation_cells.cpp
    automation_cell_tools.cpp
    automation_cell_retime.cpp
    automation_intake.cpp
    automation_intake_formats.cpp
    automation_intake_refresh.cpp
    automation_intake_snapshot.cpp
    automation_output.cpp
    automation_fx.cpp
    automation_fx_journal.cpp
    automation_fx_groups.cpp
    automation_fx_link.cpp
    automation_fx_preflight.cpp
    automation_fx_family_cel.cpp
    automation_fx_family_compositing.cpp
    automation_fx_family_core.cpp
    automation_fx_family_deformers.cpp
    automation_fx_cache.cpp
    automation_fx_family_particles.cpp
    automation_fx_particles.cpp
    automation_fx_family_filters.cpp
    automation_fx_family_procedural.cpp
    automation_fx_family_titles.cpp
    automation_fx_kinds_titles.cpp
    automation_fx_parameter_kinds.cpp
    automation_fx_profile.cpp
    automation_fx_profile_types.cpp
    automation_fx_recipes.cpp
    automation_drawing.cpp
    automation_render.cpp
    automation_render_profile.cpp
    automation_render_audio.cpp
    automation_compare.cpp
    automation_media.cpp
    automation_runtime.cpp
    automation_shutdown.cpp
    automation_stderr_bound.cpp
    automation_persistence.cpp
    automation_preflight.cpp
    automation_import.cpp
    automation_import_job.cpp
    automation_kept_opaque.cpp
    automation_root_publish.cpp
    automation_delivery.cpp
    automation_export.cpp
    automation_production.cpp
    automation_scene_check.cpp
    automation_assistance.cpp
    automation_neural.cpp
    automation_macro.cpp
    automation_macro_validation.cpp
    automation_macro_persistence.cpp
    automation_text.cpp
    automation_shared.cpp
    automation_shared_parse.cpp
    automation_media_decode.cpp
    automation_projects.cpp
    automation_studio_palette.cpp
    automation_palette_links.cpp
    automation_studio_write.cpp
    automation_studio_lifecycle.cpp
    automation_color_model.cpp
    automation_library.cpp
    automation_library_write.cpp
    automation_library_insert.cpp
    automation_scene_source.cpp
    automation_scene_access.cpp
    automation_scene_host.cpp
    automation_scene_content.cpp
    automation_scene_inventory.cpp
    automation_build_identity.cpp
    automation_helper_launch.cpp
    automation_toonzlib_programs.cpp
    automation_sandbox.cpp
    automation_sandbox_macos.cpp
    automation_sandbox_windows.cpp
    automation_configured_program.cpp
    automation_jobs.cpp
    automation_journal.cpp
    automation_journal_stubs.cpp
    automation_journal_tools.cpp
    automation_live.cpp
    automation_live_protocol.cpp
    automation_live_state.cpp
    automation_live_files.cpp
    automation_live_transport.cpp
    automation_live_scene.cpp
    automation_live_snapshot.cpp
    automation_live_history.cpp
    automation_live_session.cpp
    automation_live_document.cpp
    automation_live_domains.cpp
    automation_live_sheet.cpp
    automation_live_sheet_guards.cpp
    automation_live_sheet_snapshot.cpp
    automation_live_w6.cpp
    automation_live_sheet_undo.cpp
    automation_live_cells.cpp
    automation_live_columns.cpp
    automation_live_settings.cpp
    automation_live_objects.cpp
    automation_live_camera.cpp
    automation_live_drawing.cpp
    automation_live_fx.cpp
    automation_live_intake.cpp
    automation_live_recovery.cpp
    automation_live_curves.cpp
    automation_schema_check.cpp
    automation_live_security.cpp
    automation_live_security_posix.cpp
    automation_live_security_windows.cpp
    automation_live_connector.cpp
    automation_live_discovery.cpp
    automation_live_startup.cpp
    activechecks.cpp
    languagemanager.cpp
    commandpalette.cpp
    commandpalettenative.cpp
    widgetinspector.cpp
    themeapplication.cpp
    nativethemeapplication.cpp
    externalapplications.cpp
    nativeexternalapplications.cpp
    nativediagnosticswriter.cpp
    nativediagnostics.cpp
    diagnosticssettingswidget.cpp
    cadmiumruntime.cpp
    cadmiumdestination.cpp
    cadmiumpopup.cpp
    cadmiumpopupui.cpp
    cadmiumreviewview.cpp
    cadmiumconsensus.cpp
    cadmiumregeneration.cpp
    cadmiumsession.cpp
    cadmiumsettingswidget.cpp
    cadmiuminstaller.cpp
    cadmiumtoonzraster.cpp
    cadmiumvector.cpp
    cadmiumfullcolor.cpp
    vectoractionmenu.cpp
    functioneditorvectoraction.cpp
    amactionmenu.cpp
    functioneditortracks.cpp
    floatingpanelcommand.cpp
    canvassizepopup.cpp
    commandbar.cpp
    commandbarpopup.cpp
    history.cpp
    loadfoldercommand.cpp
    loadfolderpopup.cpp
    main.cpp
    mainwindow.cpp
    customhelplink.cpp
    splashimage.cpp
    splashrender.cpp
    matchline.cpp
    menubar.cpp
    menubarpopup.cpp
    mergecolumns.cpp
    moviegenerator.cpp
    pane.cpp
    previewer.cpp
    primitivelibrary.cpp
    previewfxmanager.cpp
    ruler.cpp
    scanlist.cpp
    functioneditorpalette.cpp
    tapp.cpp
    toolbar.cpp
    batchserversviewer.cpp
    castassetops.cpp
    castbrowseractions.cpp
    castinspector.cpp
    castviewer.cpp
    exportlevelpopup.cpp
    exportalllevelspopup.cpp
    exportscenepopup.cpp
    exportproductionarchivepopup.cpp
    productionarchive.cpp
    ${SDKROOT}/zlib-1.2.8/contrib/minizip/zip.c
    ${SDKROOT}/zlib-1.2.8/contrib/minizip/ioapi.c
    colormodelviewer.cpp
    exportpanel.cpp
    filebrowser.cpp
    filebrowserversioncontrol.cpp
    filmstrip.cpp
    matchlinecommand.cpp
    messagepanel.cpp
    tasksviewer.cpp
    testpanel.cpp
    tpanels.cpp
    xshcellmover.cpp
    xshcellviewer.cpp
    xshcolumnviewer.cpp
    columncoloreffectpopup.cpp
    xsheetdragtool.cpp
    xsheetviewer.cpp
    xshnoteviewer.cpp
    xshrowviewer.cpp
    xshtoolbar.cpp
    liverendercontroller.cpp
    selectionspacespanel.cpp
    visuallutbrowser.cpp
    ../glb/livegpu.cpp
    hybridsceneviewer.cpp
    sceneviewer.cpp
    sceneviewerevents.cpp
    viewerdraw.cpp
    aspectguides.cpp
    pegbarguides.cpp
    motionarcs.cpp
    viewerpane.cpp
    castselection.cpp
    cellselection.cpp
    columnalignment.cpp
    columnselection.cpp
    fileselection.cpp
    filmstripselection.cpp
    keyframeselection.cpp
    addfilmstripframespopup.cpp
    camerasettingspopup.cpp
    convertpopup.cpp
    convertlinestoareascommand.cpp
    rigeasecommand.cpp
    rigmappingcommand.cpp
    crashhandler.cpp
    autosaverecovery.cpp
    duplicatepopup.cpp
    dvdirtreeview.cpp
    filebrowserpopup.cpp
    formatsettingspopups.cpp
    fxparameditorpopup.cpp
    histogrampopup.cpp
    layerfooterpanel.cpp
    layerheaderpanel.cpp
    levelcreatepopup.cpp
    levelsettingspopup.cpp
    levelsettingsundo.cpp
    lipsyncpopup.cpp
    autolipsyncpopup.cpp
    magpiefileimportpopup.cpp
    outputsettingspopup.cpp
    overwritepopup.cpp
    pltgizmopopup.cpp
    pluginmanagerpopup.cpp
    preferencespopup.cpp
    projectpopup.cpp
    psdsettingspopup.cpp
    renumberpopup.cpp
    runscriptcommand.cpp
    savepresetpopup.cpp
    scanpopup.cpp
    scenebrowser.cpp
    scenebrowserversioncontrol.cpp
    hidelinestrokegui.cpp
    sceneviewercontextmenu.cpp
    scenesettingspopup.cpp
    scenecheckpane.cpp
    scriptconsolepanel.cpp
    brushpresetpanel.cpp
    toolpropertiespanel.cpp
    shortcutpopup.cpp
    soundtrackexport.cpp
    startuppopup.cpp
    subcameramanager.cpp
    kis_tablet_support_win8.cpp
    timestretchpopup.cpp
    trackerpopup.cpp
    alignmentpane.cpp
    poselibrarycommand.cpp
    posespane.cpp
    referencepanel.cpp
    purerefboard.cpp
    drawingsubstitutionpane.cpp
    drawingsubstitutionundo.cpp
    substitutionsliderpane.cpp
    storyboardtiming.cpp
    storyboardtimingcore.cpp
    storyboardpane.cpp
    mastercontrollerspane.cpp
    offsetlayerspane.cpp
    artlayermanagerpane.cpp
    spacingchartpane.cpp
    createcolourartcommand.cpp
    motionpresetspane.cpp
    riglibrarypane.cpp
    symbolspane.cpp
    vectorguideddrawingpane.cpp
    vectorizerpopup.cpp
    rasterizecommand.cpp
    vectorizerswatch.cpp
    versioncontrol.cpp
    versioncontroltimeline.cpp
    versioncontrolxmlreader.cpp
    versioncontrolxmlwriter.cpp
    versioncontrolwidget.cpp
    viewerpopup.cpp
    cellselectioncommand.cpp
    columncommand.cpp
    tonehighlightcommand.cpp
    filmstripcommand.cpp
    iocommand.cpp
    levelcommand.cpp
    viewercommand.cpp
    print.cpp
    subscenecommand.cpp
    symbolcommand.cpp
    distributecommand.cpp
    librarycommand.cpp
    svncleanupdialog.cpp
    svncommitdialog.cpp
    svndeletedialog.cpp
    svnlockdialog.cpp
    svnlockframerangedialog.cpp
    svnrevertdialog.cpp
    svnupdateandlockdialog.cpp
    svnupdatedialog.cpp
    svnpurgedialog.cpp
    vcrcommand.cpp
    xsheetcmd.cpp
    shapetweencommand.cpp
    celldata.cpp
    drawingdata.cpp
    filedata.cpp
    imageviewer.cpp
    keyframedata.cpp
    dvitemview.cpp
    dvwidgets.cpp
    flipbook.cpp
    frameheadgadget.cpp
    onionskinmaskgui.cpp
    batches.cpp
    batchtaskexecution.cpp
    tfarmstuff.cpp
    cleanuppaletteviewer.cpp
    cleanuppopup.cpp
    cleanuppreview.cpp
    cleanupsettingsmodel.cpp
    cleanupsettingspopup.cpp
    cleanupswatch.cpp
    cellkeyframedata.cpp
    cellkeyframeselection.cpp
    keyframemover.cpp
    cachefxcommand.cpp
    exportlevelcommand.cpp
    adjustlevelspopup.cpp
    adjustthicknesspopup.cpp
    binarizepopup.cpp
    fillholespopup.cpp
    brightnessandcontrastpopup.cpp
    linesfadepopup.cpp
    rendercommand.cpp
    curveio.cpp
    meshifypopup.cpp
    selectionutils.cpp
    antialiaspopup.cpp
    mergecmapped.cpp
    comboviewerpane.cpp
    historypane.cpp
    liveautomationpanel.cpp
    cleanupsettingspane.cpp
    audiorecordingpopup.cpp
    locatorpopup.cpp
    styleshortcutswitchablepanel.cpp
    reframepopup.cpp
    autoinputcellnumberpopup.cpp
    colormodelbehaviorpopup.cpp
    boardsettingspopup.cpp
    separatecolorsswatch.cpp
    separatecolorspopup.cpp
    xdtsio.cpp
    sxfio.cpp
    ocaio.cpp
    exportpdf.cpp
    importpdf.cpp
    importpdf.h
    animatedsvgexport.cpp
    exportfidelity.cpp
    lottieexport.cpp
    xdtsimportpopup.cpp
    expressionreferencemanager.cpp
    tooloptionsshortcutinvoker.cpp
    tvpjson_io.cpp
    exportxsheetpdf.cpp
    custompanelmanager.cpp
    toolpresetcommandmanager.cpp
    custompaneleditorpopup.cpp
    convertfolderpopup.cpp
    exportcameratrackpopup.cpp
    exportlayeredpsdpopup.cpp
    spineexport.cpp
    textureatlasexport.cpp
    abrimport.cpp
    deformerbake.cpp
    particlecachepopup.cpp
# Tracker file
    dummyprocessor.cpp
    metnum.cpp
    ObjectTracker.cpp
    predict3d.cpp
)

if(PLATFORM EQUAL 64)
    set(SOURCES
        ${SOURCES}
        ../stopmotion/stopmotion.cpp
        ../stopmotion/stopmotioncontroller.cpp
        ../stopmotion/webcam.cpp
        ../stopmotion/jpgconverter.cpp
        ../stopmotion/canon.cpp
        ../stopmotion/stopmotionserial.cpp
        ../stopmotion/stopmotionlight.cpp
        cameracapturelevelcontrol.cpp
        penciltestpopup.cpp
        navtageditorpopup.cpp
        xshbreadcrumbs.cpp
    )
else()
    set(SOURCES
        ${SOURCES}
        cameracapturelevelcontrol_qt.cpp
        penciltestpopup_qt.cpp
        navtageditorpopup.cpp
        xshbreadcrumbs.cpp
    )
endif()

if(WITH_PYTHON)
    set(SOURCES ${SOURCES} pythonconsolepanel.cpp)
endif()


set(OBJCSOURCES filebrowsermodel.cpp automation_activity.cpp)

# Resource file(s)
# The worker names new effects from the shipped FX string table, built in so
# that it never reads the user's config folder.
set(AUTOMATION_STRING_TABLE "${CMAKE_SOURCE_DIR}/../../stuff/config/current.txt")
configure_file(automation_strings.qrc.in
    "${CMAKE_CURRENT_BINARY_DIR}/automation_strings.qrc" @ONLY)
set(RESOURCES toonz.qrc windowsmenu.qrc automation_schemas.qrc automation_field_guides.qrc
    "${CMAKE_CURRENT_BINARY_DIR}/automation_strings.qrc")

if(BUILD_ENV_MSVC)
    set(RC_FILE toonz.rc)
endif()

ot_qt_add_resources(SOURCES ${RESOURCES})

if(BUILD_ENV_APPLE)
    #set_source_files_properties(${OBJCSOURCES} PROPERTIES LANGUAGE OBJCXX)
    set_source_files_properties(${OBJCSOURCES} PROPERTIES COMPILE_FLAGS "-x objective-c++")
endif()

ot_qt_wrap_cpp(SOURCES ${MOC_HEADERS})

if(BUILD_ENV_MSVC)
    add_executable(OpenToonz WIN32 ${HEADERS} ${SOURCES} ${OBJCSOURCES} ${RESOURCES} ${RC_FILE})
else()
    set(MACOSX_BUNDLE_ICON_FILE "OpenToonz.icns")
    set_source_files_properties(OpenToonz.icns PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    add_executable(OpenToonz MACOSX_BUNDLE OpenToonz.icns ${HEADERS} ${SOURCES} ${OBJCSOURCES} ${RESOURCES})
    add_dependencies(OpenToonz tnzcore tnzbase toonzlib colorfx tnzext image sound toonzqt tnztools tnzstdfx tfarm)
    #add_definitions(
    #    -DTNZBASE_EXPORTS
    #    -DTPARAM_EXPORTS
    #    -DTXSHEET_EXPORTS
    #    -DTFX_EXPORTS
    #    -DTAPPTOOLS_EXPORTS
    #    -DTTEST_EXPORTS
    #)
endif()

if(WITH_TRANSLATION)
    add_translation(toonz ${HEADERS} ${SOURCES})
    add_compile_translations_command(OpenToonz toonz)
endif()

if(BUILD_TARGET_WIN)
    add_definitions(
        -DUNICODE
        -D_UNICODE
    )
endif()

message("subdir: toonz")
message("Bin: " ${CMAKE_CURRENT_BINARY_DIR})
#message("Lib: " ${LIBRARY_OUTPUT_PATH})
#message("Exe: " ${EXECUTABLE_OUTPUT_PATH})
#message("Sources:" ${SOURCES})

include_directories(
    ../../sources/toonzfarm/include
    ../../sources/toonzqt
    ../../sources/stopmotion
    ../../sources/tnztools   # Required for SelectionScaleField, SelectionRotationField, etc.
)

if (WITH_CANON)
    add_definitions(-DWITH_CANON)
endif()

if (WITH_PYTHON)
    add_definitions(-DWITH_PYTHON)
endif()

# The WinTab switch exists in the customized Qt 5.15.2 only (not ported to Qt 6)
if (WITH_WINTAB AND BUILD_TARGET_WIN AND (PLATFORM EQUAL 64) AND (QT_VERSION_MAJOR EQUAL 5))
    add_definitions(-DWITH_WINTAB)
endif()

if(BUILD_ENV_APPLE)
    include_directories(../../sources/mousedragfilter)
    if(PLATFORM EQUAL 64)
        include_directories(${TURBOJPEG_INCLUDE_DIRS})
    endif()
endif()

if(BUILD_TARGET_WIN)
    if(PLATFORM EQUAL 32)
        include_directories(
            SYSTEM
            ${SDKROOT}/quicktime/QT73SDK/CIncludes
        )
    endif()
endif()

if(BUILD_ENV_MSVC)
    set(EXTRA_LIBS)
    if(CMAKE_CXX_FLAGS_DEBUG)
        target_compile_options(OpenToonz PRIVATE /EHsc) # Enable C++ Exceptions in Debug Mode.
    endif()
    if(PLATFORM EQUAL 64)
        set(EXTRA_LIBS ${EXTRA_LIBS} Qt${QT_VERSION_MAJOR}::SerialPort ${TURBOJPEG_LIB} ${OpenCV_LIBS})
        if(WITH_CANON)
            set(EXTRA_LIBS ${EXTRA_LIBS} ${CANON_LIB})
        endif()
    endif()
    target_link_libraries(OpenToonz
        ${OT_QT_WINMAIN_LIB} Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB} Qt${QT_VERSION_MAJOR}::Svg Qt${QT_VERSION_MAJOR}::Xml
        Qt${QT_VERSION_MAJOR}::Qml Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::PrintSupport Qt${QT_VERSION_MAJOR}::Multimedia Qt${QT_VERSION_MAJOR}::UiTools ${OT_QT_CORE5COMPAT_LIB}
        ${GL_LIB} ${GLUT_LIB}
        ${EXTRA_LIBS} strmiids
        tnzcore tnzbase toonzlib colorfx tnzext image sound toonzqt tnztools tnzstdfx tfarm
    )
elseif(BUILD_ENV_APPLE)
    find_library(COCOA_LIB Cocoa)

    _find_toonz_library(EXTRA_LIBS "tnzcore;tnzbase;toonzlib;colorfx;tnzext;image;sound;toonzqt;tnztools")

    # Workaround for non-standard library output locations
    set(EXTRA_LIBS ${EXTRA_LIBS} "$<TARGET_FILE:tnzstdfx>" "$<TARGET_FILE:tfarm>")
    set(X64ONLY_LIBS)
    if(PLATFORM EQUAL 64)
        set(X64ONLY_LIBS ${X64ONLY_LIBS} Qt${QT_VERSION_MAJOR}::SerialPort ${TURBOJPEG_LIB} ${OpenCV_LIBS})
        if(WITH_CANON)
            set(X64ONLY_LIBS ${X64ONLY_LIBS} ${CANON_LIB})
        endif()
    endif()

    target_link_directories(OpenToonz PRIVATE ${MYPAINT_LIB_LIBRARY_DIRS})

    target_link_libraries(OpenToonz
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB} Qt${QT_VERSION_MAJOR}::Svg Qt${QT_VERSION_MAJOR}::Xml
        Qt${QT_VERSION_MAJOR}::Qml Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::PrintSupport Qt${QT_VERSION_MAJOR}::Multimedia Qt${QT_VERSION_MAJOR}::MultimediaWidgets Qt${QT_VERSION_MAJOR}::UiTools ${OT_QT_CORE5COMPAT_LIB}
        ${GL_LIB} ${GLUT_LIB}
        ${COCOA_LIB} ${EXTRA_LIBS} ${X64ONLY_LIBS} mousedragfilter
        ${MYPAINT_LIB_LIBRARIES}
    )

    # ADDED/UPDATED: Expanded dependencies for all libs and utilities (ensures build order)
    add_dependencies(OpenToonz tnzcore tnzbase toonzlib colorfx tnzext image sound toonzqt tnztools tnzstdfx tfarm tcomposer tcleanup tconverter tfarmcontroller tfarmserver)

    # ADDED/UPDATED: Configure Info.plist for bundle (retina support etc.)
    set_target_properties(OpenToonz PROPERTIES MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/../cmake/BundleInfo.plist.in)

    # ADDED/UPDATED: Merged RPATH command (single one with both paths; || true for CI; COMMENT for logs)
    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_INSTALL_NAME_TOOL} -add_rpath @executable_path/. "$<TARGET_FILE:OpenToonz>" || true
        COMMAND ${CMAKE_INSTALL_NAME_TOOL} -add_rpath ${CMAKE_INSTALL_RPATH} "$<TARGET_FILE:OpenToonz>" || true
        COMMENT "Adding RPATHs to OpenToonz executable"
    )

elseif(BUILD_ENV_UNIXLIKE)
    _find_toonz_library(EXTRA_LIBS "tnzcore;tnzbase;toonzlib;colorfx;tnzext;image;sound;toonzqt;tnztools")

    # Workaround for non-standard library output locations
    set(EXTRA_LIBS ${EXTRA_LIBS} "$<TARGET_FILE:tnzstdfx>" "$<TARGET_FILE:tfarm>")

    set(EXTRA_LIBS ${EXTRA_LIBS} ${Boost_LIBRARIES} ${OPENBLAS_LIB} ${EXECINFO_LIBRARY})
    if(PLATFORM EQUAL 64)
        set(EXTRA_LIBS ${EXTRA_LIBS} Qt${QT_VERSION_MAJOR}::SerialPort ${TURBOJPEG_LIB} ${OpenCV_LIBS})
    endif()

    if(BUILD_TARGET_WIN)
        set(EXTRA_LIBS ${EXTRA_LIBS} ${OT_QT_WINMAIN_LIB} -lstrmiids -mwindows)
    endif()

    target_link_libraries(
        OpenToonz Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB} Qt${QT_VERSION_MAJOR}::Svg Qt${QT_VERSION_MAJOR}::Xml
        Qt${QT_VERSION_MAJOR}::Qml Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::PrintSupport Qt${QT_VERSION_MAJOR}::Multimedia Qt${QT_VERSION_MAJOR}::UiTools ${OT_QT_CORE5COMPAT_LIB}
        ${GL_LIB} ${GLUT_LIB} ${GLU_LIB}
        ${EXTRA_LIBS}
    )
endif()

target_include_directories(OpenToonz PRIVATE ${SDKROOT}/zlib-1.2.8/contrib/minizip)
target_link_libraries(OpenToonz ${Z_LIB})

if(BUILD_ENV_APPLE)
    # CMAKE_RUNTIME_OUTPUT_DIRECTORY should be equivalent to usage on windows despite empty
    # On OSX, CMAKE_RUNTIME_OUTPUT_DIRECTORY is empty; ensuring it can be used the same way as the Windows version.
    # Removed: get_target_property(bin OpenToonz LOCATION)
    # Use generator expression for runtime directory
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:OpenToonz>")
    message("CMAKE_RUNTIME_OUTPUT_DIRECTORY:" ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
endif()

# copy utility executables onto the directory after build
if(LZODRIVER_FOUND)
    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:lzocompress> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        COMMENT "Copying lzocompress to output dir"
    )
    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:lzodecompress> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        COMMENT "Copying lzodecompress to output dir"
    )
    add_dependencies(OpenToonz lzocompress lzodecompress)  # Ensures order
endif()

if(BUILD_ENV_APPLE)
    get_target_property(loc OpenToonz MACOSX_BUNDLE_NAME)
    message(" ==> App Bundle: " ${loc})
    message(" ==> Mach-o: " $<TARGET_FILE:OpenToonz>)  # Fixed: Use generator expression instead of ${bin}
    foreach(lib ${EXTRA_LIBS})
        message(" copy:" ${lib} "==>" ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
        add_custom_command(TARGET OpenToonz POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy ${lib} ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}  # UPDATED: Use CMAKE_COMMAND for portability (instead of cp)
            COMMENT "Copying lib ${lib} to output dir"
        )
    endforeach()
    # ADDED: Already included in expanded dependencies above

    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:tcomposer> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        COMMENT "Copying tcomposer to output dir"
    )
    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:tcleanup> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        COMMENT "Copying tcleanup to output dir"
    )
    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:tconverter> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        COMMENT "Copying tconverter to output dir"
    )
    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:tfarmcontroller> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        COMMENT "Copying tfarmcontroller to output dir"
    )
    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:tfarmserver> ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        COMMENT "Copying tfarmserver to output dir"
    )
    # ADDED: Already included in expanded dependencies above

    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/../Resources
        COMMENT "Creating Resources directory"
    )
    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/../install/SystemVar.ini ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/../Resources
        COMMENT "Copying SystemVar.ini to Resources"
    )

    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/../../../qss
        COMMENT "Creating qss directory"
    )

    add_custom_command(TARGET OpenToonz POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:otlut> $<TARGET_FILE_DIR:OpenToonz>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/../../thirdparty/otlut/LICENSE $<TARGET_FILE_DIR:OpenToonz>/OTLUT-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/../../thirdparty/otlut/STB-LICENSE $<TARGET_FILE_DIR:OpenToonz>/STB-LICENSE.txt
        COMMENT "Bundling OTLUT and license notices"
    )

    # REMOVED: The duplicate RPATH commands were merged at the top of if(BUILD_ENV_APPLE)
endif()

if(BUILD_ENV_UNIXLIKE AND BUILD_TARGET_WIN)
    # Setup files on Windows platform while cross compilation.
    install(
        TARGETS
            OpenToonz
        DESTINATION bin
    )

    install(
        PROGRAMS
            "$<TARGET_FILE:tcleanup>"
            "$<TARGET_FILE:tcomposer>"
            "$<TARGET_FILE:tconverter>"
            "$<TARGET_FILE:tfarmcontroller>"
            "$<TARGET_FILE:tfarmserver>"
        DESTINATION bin
    )

    if(LZODRIVER_FOUND)
        install(
            PROGRAMS
                "$<TARGET_FILE:lzocompress>"
                "$<TARGET_FILE:lzodecompress>"
            DESTINATION bin
        )
    endif()

    install(
        FILES
            "$<TARGET_FILE:tnzcore>"
            "$<TARGET_FILE:tnzbase>"
            "$<TARGET_FILE:toonzlib>"
            "$<TARGET_FILE:colorfx>"
            "$<TARGET_FILE:tnzext>"
            "$<TARGET_FILE:image>"
            "$<TARGET_FILE:sound>"
            "$<TARGET_FILE:toonzqt>"
            "$<TARGET_FILE:tnztools>"
            "$<TARGET_FILE:tnzstdfx>"
            "$<TARGET_FILE:tfarm>"
        DESTINATION bin
    )

    install(
        DIRECTORY
            ${CMAKE_SOURCE_DIR}/../../stuff
        DESTINATION share/opentoonz
    )
elseif(BUILD_ENV_UNIXLIKE AND NOT BUILD_TARGET_WIN)
    # Generated only by verified component qualification/package tooling.
    # Source builds without the optional component keep color matching usable.
    install(DIRECTORY ${CMAKE_BINARY_DIR}/bin/neural-style DESTINATION bin OPTIONAL
            USE_SOURCE_PERMISSIONS)
    # Setup files on Linux/Unix platform.
    # not essential since the binary can run in-place,
    # but useful for package managers.
    #
    # Note that its assumed the destination can be either
    # - /opt/opentoonz
    # - /usr
    install(
        TARGETS
            OpenToonz
        DESTINATION bin
    )

    install(
        PROGRAMS
            "$<TARGET_FILE:tcleanup>"
            "$<TARGET_FILE:tcomposer>"
            "$<TARGET_FILE:tconverter>"
            "$<TARGET_FILE:tfarmcontroller>"
            "$<TARGET_FILE:tfarmserver>"
        DESTINATION bin
    )

    # lowercase symlink so the .desktop file's Exec=opentoonz keeps working
    install(CODE "
      file(REMOVE \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/opentoonz\")
      execute_process(COMMAND \"${CMAKE_COMMAND}\" -E create_symlink
                      OpenToonz
                      \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/opentoonz\")
    ")

    if(LZODRIVER_FOUND)
        install(
            PROGRAMS
                "$<TARGET_FILE:lzocompress>"
                "$<TARGET_FILE:lzodecompress>"
            DESTINATION bin
        )
    endif()

    install(
        FILES
            "$<TARGET_FILE:tnzcore>"
            "$<TARGET_FILE:tnzbase>"
            "$<TARGET_FILE:toonzlib>"
            "$<TARGET_FILE:colorfx>"
            "$<TARGET_FILE:tnzext>"
            "$<TARGET_FILE:image>"
            "$<TARGET_FILE:sound>"
            "$<TARGET_FILE:toonzqt>"
            "$<TARGET_FILE:tnztools>"
            "$<TARGET_FILE:tnzstdfx>"
            "$<TARGET_FILE:tfarm>"
        DESTINATION lib/opentoonz
    )

    install(
        DIRECTORY
            ${CMAKE_SOURCE_DIR}/../../stuff
        DESTINATION share/opentoonz
    )

endif()

# Optional regression target for the Spine export math (spineexport.h,
# header-only helpers).
option(BUILD_SPINE_EXPORT_TESTS "Build the Spine export math test" ${BUILD_TESTS})
if(BUILD_SPINE_EXPORT_TESTS)
    add_executable(spineexport_test tests/spineexport_test.cpp)
    target_include_directories(spineexport_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME spineexport COMMAND spineexport_test)
endif()

option(BUILD_PUREREF_TESTS "Build the PureRef board import regression test" ${BUILD_TESTS})
if(BUILD_PUREREF_TESTS)
    add_executable(purerefboard_test tests/purerefboard_test.cpp purerefboard.cpp)
    target_include_directories(purerefboard_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(purerefboard_test PRIVATE Qt${QT_VERSION_MAJOR}::Core
        Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME purerefboard COMMAND purerefboard_test)
    set_tests_properties(purerefboard PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
endif()

# Optional regression target for the helpers of Distribute to Layers / Frames
# (distributeutil.h, header-only).
option(BUILD_DISTRIBUTE_TESTS "Build the Distribute to Layers/Frames helpers test" ${BUILD_TESTS})
if(BUILD_DISTRIBUTE_TESTS)
    add_executable(distributeutil_test tests/distributeutil_test.cpp)
    target_include_directories(distributeutil_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME distributeutil COMMAND distributeutil_test)
endif()

# Optional regression target for the sample range a movie export takes from a
# scene's sound (moviesoundrange.h, header-only).
option(BUILD_MOVIE_SOUND_TESTS "Build the movie soundtrack range test" ${BUILD_TESTS})
if(BUILD_MOVIE_SOUND_TESTS)
    add_executable(moviesoundrange_test tests/moviesoundrange_test.cpp)
    target_include_directories(moviesoundrange_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME moviesoundrange COMMAND moviesoundrange_test)
    set_tests_properties(moviesoundrange PROPERTIES LABELS regression)
endif()

option(BUILD_CADMIUM_TESTS "Build Cadmium native adapter and workflow regression tests" ${BUILD_TESTS})
if(BUILD_CADMIUM_TESTS)
    foreach(adapter toonzraster fullcolor vector)
        add_executable(cadmium_${adapter}_test
            tests/cadmium${adapter}_test.cpp cadmium${adapter}.cpp)
        target_include_directories(cadmium_${adapter}_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(cadmium_${adapter}_test PRIVATE
            Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets
            Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB}
            tnzcore tnzbase tnzext toonzlib ${GL_LIB} ${GLUT_LIB})
        add_test(NAME cadmium_${adapter} COMMAND cadmium_${adapter}_test)
    endforeach()
    # The vector test needs an OpenGL context and skips without one
    set_tests_properties(cadmium_vector PROPERTIES SKIP_RETURN_CODE 77)
    add_custom_target(cadmium_tests DEPENDS cadmium_toonzraster_test cadmium_fullcolor_test cadmium_vector_test)
endif()

if(BUILD_CADMIUM_TESTS)
    add_executable(cadmium_codec_test tests/cadmiumcodec_test.cpp)
    target_include_directories(cadmium_codec_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cadmium_codec_test PRIVATE Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui tnzcore)
    add_test(NAME cadmium_codec COMMAND cadmium_codec_test)
    # Each test owns its MOC output. Reusing OpenToonz's generated sources
    # lets independent MSBuild projects race to write the same file.
    # The application's manual Qt wrapper disables AUTOMOC on these headers.
    # Re-enable their scan for the tests; OpenToonz still uses manual MOC.
    set_source_files_properties(cadmiumruntime.h cadmiumsettingswidget.h cadmiuminstaller.h
        PROPERTIES SKIP_AUTOMOC OFF)
    add_executable(cadmium_settings_test tests/cadmiumsettings_test.cpp
        cadmiumruntime.cpp cadmiumsettingswidget.cpp cadmiuminstaller.cpp
        cadmiumruntime.h cadmiumsettingswidget.h cadmiuminstaller.h)
    set_target_properties(cadmium_settings_test PROPERTIES AUTOMOC ON)
    target_include_directories(cadmium_settings_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cadmium_settings_test PRIVATE Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Network)
    add_test(NAME cadmium_settings COMMAND cadmium_settings_test)
    add_dependencies(cadmium_tests cadmium_codec_test cadmium_settings_test)
endif()

if(BUILD_CADMIUM_TESTS)
    add_executable(cadmium_pipeline_test tests/cadmiumpipeline_test.cpp
        cadmiumruntime.cpp cadmiumtoonzraster.cpp cadmiumvector.cpp cadmiumfullcolor.cpp cadmiumconsensus.cpp
        cadmiumruntime.h)
    set_target_properties(cadmium_pipeline_test PROPERTIES AUTOMOC ON)
    target_include_directories(cadmium_pipeline_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cadmium_pipeline_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB}
        tnzcore tnzbase tnzext toonzlib ${GL_LIB} ${GLUT_LIB})
    add_test(NAME cadmium_pipeline COMMAND cadmium_pipeline_test)
    set_tests_properties(cadmium_pipeline PROPERTIES SKIP_RETURN_CODE 77)
    add_dependencies(cadmium_tests cadmium_pipeline_test)
endif()

if(BUILD_CADMIUM_TESTS)
    add_executable(cadmium_metadata_test tests/cadmiummetadata_test.cpp)
    target_include_directories(cadmium_metadata_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cadmium_metadata_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui
        tnzcore tnzbase tnzext toonzlib image)
    add_test(NAME cadmium_metadata COMMAND cadmium_metadata_test)
    add_dependencies(cadmium_tests cadmium_metadata_test)
endif()

if(BUILD_CADMIUM_TESTS)
    add_executable(cadmium_installer_test tests/cadmiuminstaller_test.cpp cadmiuminstaller.cpp
        cadmiuminstaller.h)
    set_target_properties(cadmium_installer_test PROPERTIES AUTOMOC ON)
    target_include_directories(cadmium_installer_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cadmium_installer_test PRIVATE Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Network)
    add_test(NAME cadmium_installer COMMAND cadmium_installer_test)
    set_tests_properties(cadmium_installer PROPERTIES SKIP_RETURN_CODE 77)
    add_dependencies(cadmium_tests cadmium_installer_test)
endif()

if(BUILD_CADMIUM_TESTS)
    add_executable(cadmium_save_test tests/cadmiumsave_test.cpp)
    target_include_directories(cadmium_save_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cadmium_save_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui
        tnzcore tnzbase tnzext toonzlib image OpenEXR::OpenEXR)
    add_test(NAME cadmium_save COMMAND cadmium_save_test)
    add_dependencies(cadmium_tests cadmium_save_test)
endif()

if(BUILD_CADMIUM_TESTS)
    add_executable(cadmium_destination_test tests/cadmiumdestination_test.cpp cadmiumdestination.cpp)
    target_include_directories(cadmium_destination_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cadmium_destination_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui
        tnzcore tnzbase tnzext toonzlib image)
    add_test(NAME cadmium_destination COMMAND cadmium_destination_test)
    add_dependencies(cadmium_tests cadmium_destination_test)
endif()

if(BUILD_CADMIUM_TESTS)
    add_executable(cadmium_color_test tests/cadmiumcolor_test.cpp)
    target_include_directories(cadmium_color_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cadmium_color_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui tnzcore)
    add_test(NAME cadmium_color COMMAND cadmium_color_test)
    add_dependencies(cadmium_tests cadmium_color_test)
endif()

if(BUILD_CADMIUM_TESTS)
    foreach(workflow consensus regeneration session workflow)
        set(cadmium_workflow_sources cadmiumconsensus.cpp)
        if(NOT workflow STREQUAL "consensus")
            list(APPEND cadmium_workflow_sources cadmiumregeneration.cpp)
        endif()
        if(workflow STREQUAL "session" OR workflow STREQUAL "workflow")
            list(APPEND cadmium_workflow_sources cadmiumsession.cpp)
        endif()
        add_executable(cadmium_${workflow}_test tests/cadmium${workflow}_test.cpp ${cadmium_workflow_sources})
        target_include_directories(cadmium_${workflow}_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(cadmium_${workflow}_test PRIVATE
            Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui
            tnzcore tnzbase tnzext toonzlib image)
        add_test(NAME cadmium_${workflow} COMMAND cadmium_${workflow}_test)
        add_dependencies(cadmium_tests cadmium_${workflow}_test)
        set_tests_properties(cadmium_${workflow} PROPERTIES TIMEOUT 120)
    endforeach()
    add_executable(cadmium_reviewview_test tests/cadmiumreviewview_test.cpp cadmiumreviewview.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/moc_cadmiumreviewview.cpp)
    target_include_directories(cadmium_reviewview_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cadmium_reviewview_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME cadmium_reviewview COMMAND cadmium_reviewview_test)
    add_dependencies(cadmium_tests cadmium_reviewview_test)
    set_tests_properties(cadmium_reviewview PROPERTIES TIMEOUT 120)

    set_tests_properties(
        cadmium_toonzraster cadmium_fullcolor cadmium_vector cadmium_codec
        cadmium_settings cadmium_metadata cadmium_save cadmium_destination cadmium_color
        PROPERTIES TIMEOUT 120)
endif()

if(TARGET ui_qt_catalogs)
    add_dependencies(OpenToonz ui_qt_catalogs)
endif()
if(BUILD_CADMIUM_TESTS)
    target_link_libraries(cadmium_vector_test PRIVATE toonzqt)
    target_link_libraries(cadmium_settings_test PRIVATE toonzqt)
    target_link_libraries(cadmium_reviewview_test PRIVATE toonzqt)
    target_link_libraries(cadmium_pipeline_test PRIVATE toonzqt)
endif()

# Shared native UI ports; use the same objects and behavior in CI as in the app.
target_sources(OpenToonz PRIVATE mediacachepopup.cpp mediacachepopup.h)
target_link_libraries(OpenToonz spdlog::spdlog_header_only Threads::Threads)
if(APPLE)
    # The worker checks a configured program's code signature without
    # running it (automation_configured_program.cpp).
    find_library(SECURITY_LIB Security)
    target_link_libraries(OpenToonz ${SECURITY_LIB})
endif()
if(WIN32)
    target_compile_definitions(OpenToonz PRIVATE SPDLOG_WCHAR_FILENAMES)
    target_link_libraries(OpenToonz shell32 bcrypt advapi32 userenv)
endif()

if(BUILD_UI_PORT_TESTS)
    add_executable(mcp_path_test
        automation_context.cpp automation_error.cpp automation_path.cpp
        automation_journal.cpp automation_journal_stubs.cpp
        automation_files.cpp automation_ownership.cpp
        automation_root_publish.cpp automation_animation.cpp
        automation_bake_report.cpp tests/automation_path_test.cpp)
    target_include_directories(mcp_path_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    set_target_properties(mcp_path_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mcp-tests")
    target_link_libraries(mcp_path_test PRIVATE
        toonzlib tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    if(APPLE)
        add_test(NAME mcp_path_authority COMMAND ${CMAKE_COMMAND} -E env
            "DYLD_LIBRARY_PATH=$<TARGET_FILE_DIR:OpenToonz>"
            "$<TARGET_FILE:mcp_path_test>")
    elseif(WIN32)
        # Run with the packaged application folder on PATH: the toonz DLLs
        # need third-party DLLs that only the package gathers.
        add_test(NAME mcp_path_authority COMMAND mcp_path_test)
    else()
        # The build-tree RPATH ($ORIGIN/../lib/opentoonz) fits bin/, not
        # mcp-tests/, so name the folder of the toonz libraries explicitly.
        add_test(NAME mcp_path_authority COMMAND ${CMAKE_COMMAND} -E env
            "LD_LIBRARY_PATH=$<TARGET_FILE_DIR:toonzlib>"
            "$<TARGET_FILE:mcp_path_test>")
    endif()
    set_tests_properties(mcp_path_authority PROPERTIES TIMEOUT 30)
    add_dependencies(OpenToonz mcp_path_test)
    add_executable(mcp_live_protocol_test
        automation_build_identity.cpp
        automation_error.cpp automation_schema_check.cpp
        automation_live_protocol.cpp automation_live_state.cpp
        automation_live_files.cpp
        tests/automation_live_protocol_test.cpp)
    target_compile_definitions(mcp_live_protocol_test PRIVATE
        AUTOMATION_LIVE_PROTOCOL_STANDALONE AUTOMATION_IDENTITY_EXECUTABLE_ONLY)
    target_include_directories(mcp_live_protocol_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    set_target_properties(mcp_live_protocol_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mcp-tests")
    target_link_libraries(mcp_live_protocol_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Threads::Threads)
    add_test(NAME mcp_live_protocol COMMAND mcp_live_protocol_test)
    set_tests_properties(mcp_live_protocol PROPERTIES TIMEOUT 30)
    add_dependencies(OpenToonz mcp_live_protocol_test)
    add_executable(mcp_live_race_test
        automation_build_identity.cpp
        automation_error.cpp automation_schema_check.cpp
        automation_live_protocol.cpp automation_live_state.cpp
        automation_live_files.cpp
        tests/automation_live_race_test.cpp)
    target_compile_definitions(mcp_live_race_test PRIVATE
        AUTOMATION_LIVE_RACE_STANDALONE AUTOMATION_IDENTITY_EXECUTABLE_ONLY)
    target_include_directories(mcp_live_race_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    set_target_properties(mcp_live_race_test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mcp-tests")
    target_link_libraries(mcp_live_race_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Threads::Threads)
    add_test(NAME mcp_live_race COMMAND mcp_live_race_test)
    set_tests_properties(mcp_live_race PROPERTIES TIMEOUT 30)
    add_dependencies(OpenToonz mcp_live_race_test)
    if(WIN32)
        add_executable(windows_ci_live_test tests/windows_ci_live_test.cpp)
        target_include_directories(windows_ci_live_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        set_target_properties(windows_ci_live_test PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mcp-tests")
        target_link_libraries(windows_ci_live_test PRIVATE Qt${QT_VERSION_MAJOR}::Core advapi32)
        add_dependencies(OpenToonz windows_ci_live_test)
        add_executable(windows_ci_live_launcher
            tests/windows_ci_live_launcher.cpp tests/windows_ci_live_broker.cpp)
        target_include_directories(windows_ci_live_launcher PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        set_target_properties(windows_ci_live_launcher PROPERTIES
            WIN32_EXECUTABLE FALSE
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mcp-tests")
        target_link_libraries(windows_ci_live_launcher PRIVATE
            Qt${QT_VERSION_MAJOR}::Core advapi32 bcrypt netapi32 userenv user32)
        add_dependencies(OpenToonz windows_ci_live_launcher)
    endif()
    if(UNIX)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_executable(mcp_containment_test
            automation_containment.cpp automation_error.cpp
            tests/automation_containment_test.cpp)
        target_compile_definitions(mcp_containment_test PRIVATE AUTOMATION_CONTAINMENT_TESTING)
        target_include_directories(mcp_containment_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        set_target_properties(mcp_containment_test PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mcp-tests")
        target_link_libraries(mcp_containment_test PRIVATE
            Qt${QT_VERSION_MAJOR}::Core Threads::Threads)
        add_test(NAME mcp_containment COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../../../ci-scripts/mcp_containment_acceptance.py"
            --executable "$<TARGET_FILE:mcp_containment_test>")
        set_tests_properties(mcp_containment PROPERTIES TIMEOUT 90)
        add_dependencies(OpenToonz mcp_containment_test)
        add_executable(mcp_live_security_test
            automation_build_identity.cpp
            automation_error.cpp automation_schema_check.cpp
            automation_live_protocol.cpp
            automation_live_security.cpp automation_live_security_posix.cpp
            automation_live_connector.cpp automation_live_discovery.cpp
            automation_process.cpp
            automation_live_state.cpp
            automation_live_files.cpp
            automation_live_transport.cpp tests/automation_live_security_test.cpp)
        target_include_directories(mcp_live_security_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_compile_definitions(mcp_live_security_test PRIVATE
            AUTOMATION_IDENTITY_EXECUTABLE_ONLY AUTOMATION_SECURITY_TEST_USER)
        set_target_properties(mcp_live_security_test PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mcp-tests")
        target_link_libraries(mcp_live_security_test PRIVATE
            Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Network)
        add_test(NAME mcp_live_security COMMAND mcp_live_security_test)
        set_tests_properties(mcp_live_security PROPERTIES TIMEOUT 60)
        add_dependencies(OpenToonz mcp_live_security_test)
    endif()
    # The test-only programs are built into mcp-fixtures at the root of the
    # build tree, a folder above the application on every platform, and are
    # never copied into the application or its folder: a copy of the
    # application carries none of them. The tests find them by looking for an
    # mcp-fixtures folder above the application (fixtureProgram in
    # tests/mcp_fixture_program.h, fixture_program in ci-scripts/mcp_worker.py).
    set(MCP_FIXTURE_DIRECTORY "${CMAKE_BINARY_DIR}/mcp-fixtures")
    add_executable(mcp_ffprobe_fixture tests/mcp_ffprobe_fixture.cpp)
    target_compile_features(mcp_ffprobe_fixture PRIVATE cxx_std_17)
    target_link_libraries(mcp_ffprobe_fixture PRIVATE Threads::Threads)
    if(WIN32)
        target_link_libraries(mcp_ffprobe_fixture PRIVATE shell32)
    endif()
    set_target_properties(mcp_ffprobe_fixture PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${MCP_FIXTURE_DIRECTORY}")
    foreach(configuration IN LISTS CMAKE_CONFIGURATION_TYPES)
        string(TOUPPER "${configuration}" configuration_upper)
        set_target_properties(mcp_ffprobe_fixture PROPERTIES
            "RUNTIME_OUTPUT_DIRECTORY_${configuration_upper}"
            "${MCP_FIXTURE_DIRECTORY}")
    endforeach()
    add_dependencies(OpenToonz mcp_ffprobe_fixture)
    # A stand-in Rhubarb for the lip-sync analysis tests (contract w7-audio
    # §5); tests copy it into a private tool directory as rhubarb.
    add_executable(mcp_fake_rhubarb tests/mcp_fake_rhubarb.cpp)
    target_compile_features(mcp_fake_rhubarb PRIVATE cxx_std_17)
    set_target_properties(mcp_fake_rhubarb PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${MCP_FIXTURE_DIRECTORY}")
    foreach(configuration IN LISTS CMAKE_CONFIGURATION_TYPES)
        string(TOUPPER "${configuration}" configuration_upper)
        set_target_properties(mcp_fake_rhubarb PROPERTIES
            "RUNTIME_OUTPUT_DIRECTORY_${configuration_upper}"
            "${MCP_FIXTURE_DIRECTORY}")
    endforeach()
    add_dependencies(OpenToonz mcp_fake_rhubarb)
    target_sources(OpenToonz PRIVATE tests/automation_media_process_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_runtime_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_render_profile_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_compare_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_helper_launch_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_sandbox_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_configured_program_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_jobs_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_journal_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_drawing_analysis_test.cpp)
    target_sources(OpenToonz PRIVATE mcphandoffintegrationtest.cpp mcphandoffintegrationtest.h)
    target_sources(OpenToonz PRIVATE tests/automation_fx_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_fx_authoring_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_color_composite_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_fx_finishing_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_fx_preflight_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_fx_admission_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_fx_registry_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_fx_kinds_titles_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_deformer_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_plastic_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_tracker_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_group_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_nested_group_probe_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_subxsheet_probe_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_subxsheet_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_annotation_probe_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_annotation_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_remap_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_timeline_retime_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_production_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_scene_check_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_sheet_record_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_cells_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_level_lifecycle_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_intake_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_motion_path_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_audio_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_audio_decode_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_rig_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_ik_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_pose_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_cast_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_inbetween_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_morph_hints_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_shared_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_palette_links_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_studio_write_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_library_write_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_files_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_resources_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_fx_color_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_fx_seexpr_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_scene_host_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_import_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_storyboard_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_lipsync_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_recovery_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_media_cache_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_vector_opacity_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_png_alpha_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_stderr_bound_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_drawing_digest_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_bake_report_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_conversion_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_cleanup_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_svg_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_vector_regions_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_style_key_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_gradient_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_vector_geometry_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_vector_fill_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_raster_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_assistance_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_meta_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_macro_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_text_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_brush_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_palette_types_test.cpp)
    target_sources(OpenToonz PRIVATE
        tests/automation_animation_test.cpp tests/automation_animation_test.h
        tests/automation_animation_targets_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_dispatch_test.cpp)
    target_sources(OpenToonz PRIVATE
        tests/automation_expression_test.cpp tests/automation_expression_test.h)
    target_sources(OpenToonz PRIVATE tests/automation_live_protocol_test.cpp)
    target_sources(OpenToonz PRIVATE tests/automation_live_race_test.cpp)
    target_sources(OpenToonz PRIVATE
        tests/mcp_live_generation_test.cpp tests/mcp_live_generation_test.h)
    target_sources(OpenToonz PRIVATE
        tests/mcp_live_history_test.cpp tests/mcp_live_history_test.h
        tests/mcp_live_scene_test.cpp tests/mcp_live_scene_test.h
        tests/mcp_live_profile_test.cpp tests/mcp_live_profile_test.h
        tests/mcp_live_session_test.cpp tests/mcp_live_session_test.h
        tests/mcp_live_panel_test.cpp tests/mcp_live_panel_test.h
        tests/mcp_live_document_test.cpp tests/mcp_live_document_test.h
        tests/mcp_live_intake_test.cpp tests/mcp_live_intake_test.h
        tests/mcp_live_recovery_test.cpp tests/mcp_live_recovery_test.h
        tests/mcp_live_drawing_test.cpp tests/mcp_live_drawing_test.h
        tests/mcp_live_lifecycle_test.cpp tests/mcp_live_lifecycle_test.h
        tests/mcp_live_disabled_test.cpp tests/mcp_live_disabled_test.h
        tests/mcp_old_scene_test.cpp tests/mcp_old_scene_test.h
        tests/mcp_live_fx_test.cpp tests/mcp_live_fx_test.h)
    target_sources(OpenToonz PRIVATE
        tests/mcp_live_sheet_fixture.cpp tests/mcp_live_sheet_fixture.h
        tests/mcp_live_sheet_test.cpp tests/mcp_live_sheet_test.h
        tests/mcp_live_sheet_undo_test.cpp tests/mcp_live_sheet_oracle_test.cpp
        tests/mcp_live_cells_test.cpp tests/mcp_live_columns_test.cpp
        tests/mcp_live_settings_test.cpp tests/mcp_live_objects_test.cpp
        tests/mcp_live_camera_test.cpp tests/mcp_live_curves_test.cpp
        tests/mcp_live_curves_fx_test.cpp)
    target_sources(OpenToonz PRIVATE
        mcpliveintegrationtest.cpp mcpliveintegrationtest.h
        tests/mcp_live_calibration.cpp tests/mcp_live_calibration.h
        tests/mcp_live_security_fixture.cpp tests/mcp_live_security_fixture.h)
    target_sources(OpenToonz PRIVATE nativeuiintegrationtest.cpp nativeuiintegrationtest.h
        animationworkflowintegrationtest.cpp animationworkflowintegrationtest.h)
    target_sources(OpenToonz PRIVATE batchtaskintegrationtest.cpp batchtaskintegrationtest.h)
    target_sources(OpenToonz PRIVATE
        editorcommandsintegrationtest.cpp editorcommandsintegrationtest.h)
    target_sources(OpenToonz PRIVATE batchtaskviewintegrationtest.cpp batchtaskviewintegrationtest.h)
    target_sources(OpenToonz PRIVATE
        workflowlifetimeintegrationtest.cpp workflowlifetimeintegrationtest.h)
    target_sources(OpenToonz PRIVATE
        rasterpasteintegrationtest.cpp rasterpasteintegrationtest.h)
    target_sources(OpenToonz PRIVATE
        custompanelintegrationtest.cpp custompanelintegrationtest.h)
    target_sources(OpenToonz PRIVATE
        uimemoryintegrationtest.cpp uimemoryintegrationtest.h)
    target_sources(OpenToonz PRIVATE
        renderprogressintegrationtest.inc renderprogressintegrationtest.h)
    target_sources(OpenToonz PRIVATE
        drawingcacheintegrationtest.cpp drawingcacheintegrationtest.h)
    target_sources(OpenToonz PRIVATE artistworkflowbenchmark.cpp artistworkflowbenchmark.h)
    target_sources(OpenToonz PRIVATE mediacacheintegrationtest.cpp mediacacheintegrationtest.h)
    target_sources(OpenToonz PRIVATE functionworkflowintegrationtest.cpp functionworkflowintegrationtest.h)
    target_sources(OpenToonz PRIVATE functiontimingintegrationtest.cpp functiontimingintegrationtest.h
        castvectorintegrationtest.cpp castvectorintegrationtest.h
        combinedfidelityintegrationtest.cpp combinedfidelityintegrationtest.h)
    target_sources(OpenToonz PRIVATE libraryprovenanceintegrationtest.cpp)
    target_sources(OpenToonz PRIVATE functionrigbenchmarkintegrationtest.cpp functionrigbenchmarkintegrationtest.h)
    target_sources(OpenToonz PRIVATE offlineglworkflowintegrationtest.cpp offlineglworkflowintegrationtest.h)
    target_sources(OpenToonz PRIVATE iconlifecycleintegrationtest.cpp iconlifecycleintegrationtest.h)
    add_dependencies(OpenToonz tconverter)
    target_compile_definitions(OpenToonz PRIVATE BUILD_UI_PORT_TESTS)
    target_compile_definitions(toonzlib PRIVATE BUILD_UI_PORT_TESTS)
    target_compile_definitions(toonzqt PRIVATE BUILD_UI_PORT_TESTS)
    add_custom_target(ui_port_tests)
    target_sources(OpenToonz PRIVATE castworkflowintegrationtest.cpp
        castinterruptionintegrationtest.cpp castinterruptionintegrationtest.h)
    add_dependencies(ui_port_tests ui_functionworkflow_test ui_functioncurveoperations_test castworkflow_test activechecks_test activecheckscolumn_test)
    target_sources(OpenToonz PRIVATE vectorworkflowintegrationtest.cpp vectorworkflowintegrationtest.h)
    target_sources(OpenToonz PRIVATE
        vectorizerhandoffintegrationtest.cpp vectorizerhandoffintegrationtest.h)
    target_sources(OpenToonz PRIVATE opacityrenderintegrationtest.cpp opacityrenderintegrationtest.h)
    target_sources(OpenToonz PRIVATE nativeprocessmemory.cpp nativeprocessmemory.h)
    if(WIN32)
        target_link_libraries(OpenToonz psapi)
    endif()
    target_sources(OpenToonz PRIVATE strokeopacityeditintegrationtest.cpp strokeopacityeditintegrationtest.h)
    target_sources(OpenToonz PRIVATE fillworkflowintegrationtest.cpp fillworkflowintegrationtest.h)
    target_sources(OpenToonz PRIVATE contourworkflowintegrationtest.cpp contourworkflowintegrationtest.h)
    target_sources(OpenToonz PRIVATE brushworkflowintegrationtest.cpp brushworkflowintegrationtest.h)
    add_dependencies(ui_port_tests contour_outline_test)
    add_dependencies(ui_port_tests pli_opacityprofile_test morphworkflow_test)
    add_dependencies(ui_port_tests widthprofilemanager_test selectionopacity_test styleanimationcopy_test svg_opacity_test)
    function(add_ui_port_test name)
        add_executable(ui_${name}_test ${ARGN})
        target_include_directories(ui_${name}_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(ui_${name}_test PRIVATE
            Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets)
        if(name STREQUAL "themeapplication")
            add_test(NAME ui_${name} COMMAND ui_${name}_test "${CMAKE_SOURCE_DIR}/../../stuff/config/qss")
        elseif(name STREQUAL "diagnosticswriter")
            # The sentinels the MCP adapter's redaction tests read too (tools/mcp/src/redact.test.ts).
            add_test(NAME ui_${name} COMMAND ui_${name}_test
                "${CMAKE_SOURCE_DIR}/../../tools/mcp/fixtures/redaction-sentinels.json")
        else()
            add_test(NAME ui_${name} COMMAND ui_${name}_test)
        endif()
        set_tests_properties(ui_${name} PROPERTIES TIMEOUT 120)
        add_dependencies(ui_port_tests ui_${name}_test)
    endfunction()
    add_ui_port_test(commandpalette tests/commandpalette_test.cpp commandpalette.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/moc_commandpalette.cpp)
    # ot_qt_add_resources already marked the source .qrc SKIP_AUTORCC.
    add_ui_port_test(windowsmenu tests/windowsmenu_test.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/qrc_windowsmenu.cpp)
    add_ui_port_test(widgetinspector tests/widgetinspector_test.cpp widgetinspector.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/moc_widgetinspector.cpp)
    add_ui_port_test(themeapplication tests/themeapplication_test.cpp themeapplication.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/moc_themeapplication.cpp)
    add_ui_port_test(externalapplications tests/externalapplications_test.cpp externalapplications.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/moc_externalapplications.cpp)
    add_ui_port_test(themeproperties tests/themeproperties_test.cpp)
    add_ui_port_test(mediacache tests/mediacache_test.cpp)
    target_compile_definitions(ui_mediacache_test PRIVATE MEDIA_CACHE_TEST_HOOKS)
    target_link_libraries(ui_mediacache_test PRIVATE Threads::Threads)
    target_link_libraries(ui_themeproperties_test PRIVATE toonzqt)
    add_ui_port_test(uitranslations tests/uitranslations_test.cpp)
    target_link_libraries(ui_uitranslations_test PRIVATE toonzqt)
    if(NOT OT_QT_LRELEASE_EXECUTABLE)
        if(QT_VERSION_MAJOR EQUAL 6)
            set(OT_QT_LRELEASE_EXECUTABLE Qt6::lrelease)
        else()
            set(OT_QT_LRELEASE_EXECUTABLE ${Qt5_LRELEASE_EXECUTABLE})
        endif()
    endif()
    set(ui_language_fixture_root "${CMAKE_CURRENT_BINARY_DIR}/ui-language-fixtures")
    set(ui_language_fixture_outputs)
    foreach(fixture a b)
        if(fixture STREQUAL "a")
            set(fixture_directory "${ui_language_fixture_root}/FixtureA")
        else()
            set(fixture_directory "${ui_language_fixture_root}/FixtureB")
        endif()
        set(fixture_compiled "${fixture_directory}/toonz.qm")
        add_custom_command(OUTPUT "${fixture_compiled}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${fixture_directory}"
            COMMAND ${OT_QT_LRELEASE_EXECUTABLE}
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_language_${fixture}.ts"
                -qm "${fixture_compiled}"
            DEPENDS "tests/fixtures/ui_language_${fixture}.ts" VERBATIM)
        list(APPEND ui_language_fixture_outputs "${fixture_compiled}")
        foreach(module toonzqt tnzcore toonzlib colorfx tnztools image qtbase)
            set(fixture_copy "${fixture_directory}/${module}.qm")
            add_custom_command(OUTPUT "${fixture_copy}"
                COMMAND ${CMAKE_COMMAND} -E copy "${fixture_compiled}" "${fixture_copy}"
                DEPENDS "${fixture_compiled}" VERBATIM)
            list(APPEND ui_language_fixture_outputs "${fixture_copy}")
        endforeach()
    endforeach()
    add_custom_target(ui_language_fixtures DEPENDS ${ui_language_fixture_outputs})
    add_executable(ui_languagemanager_test tests/languagemanager_test.cpp languagemanager.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/moc_languagemanager.cpp)
    target_include_directories(ui_languagemanager_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(ui_languagemanager_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets toonzqt)
    add_dependencies(ui_languagemanager_test ui_language_fixtures)
    add_dependencies(ui_port_tests ui_languagemanager_test)
    if(WITH_TRANSLATION)
        add_test(NAME ui_languagemanager COMMAND ui_languagemanager_test
            "${ui_language_fixture_root}" "${CMAKE_SOURCE_DIR}/../../stuff/config/loc")
    else()
        add_test(NAME ui_languagemanager COMMAND ui_languagemanager_test "${ui_language_fixture_root}")
    endif()
    set_tests_properties(ui_languagemanager PROPERTIES TIMEOUT 120)
    add_ui_port_test(messagehistory tests/messagehistory_test.cpp)
    target_link_libraries(ui_messagehistory_test PRIVATE toonzqt tnzcore Threads::Threads)
    add_ui_port_test(diagnosticswriter tests/nativediagnosticswriter_test.cpp
        nativediagnosticswriter.cpp)
    add_ui_port_test(diagnosticsservice tests/nativediagnostics_service_test.cpp
        nativediagnosticswriter.cpp nativediagnostics.cpp diagnosticssettingswidget.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/moc_nativediagnostics.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/moc_diagnosticssettingswidget.cpp)
    target_link_libraries(ui_diagnosticsservice_test PRIVATE toonzqt tnzcore)
    foreach(diagnostic_target ui_diagnosticswriter_test ui_diagnosticsservice_test)
        target_link_libraries(${diagnostic_target} PRIVATE spdlog::spdlog_header_only Threads::Threads)
        if(WIN32)
            target_compile_definitions(${diagnostic_target} PRIVATE SPDLOG_WCHAR_FILENAMES)
        endif()
    endforeach()

endif()

if(BUILD_RELIABILITY_TESTS)
    add_executable(levelselection_test tests/levelselection_test.cpp)
    target_include_directories(levelselection_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(levelselection_test PRIVATE
        toonzlib tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME levelselection COMMAND levelselection_test)
    set_tests_properties(levelselection PROPERTIES LABELS regression)
endif()

option(BUILD_PROCESS_PROGRESS_TESTS "Build the external tool wait test" ${BUILD_TESTS})
if(BUILD_PROCESS_PROGRESS_TESTS)
    add_executable(processprogress_test tests/processprogress_test.cpp)
    target_include_directories(processprogress_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(processprogress_test Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME processprogress COMMAND processprogress_test)
    set_tests_properties(processprogress PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

option(BUILD_PACKAGE_SMOKE_TESTS "Include the installed application lifecycle fixture" OFF)
if(BUILD_SEEXPR_TESTS OR BUILD_PACKAGE_SMOKE_TESTS)
    target_sources(OpenToonz PRIVATE seexprnativeintegrationtest.cpp seexprnativeintegrationtest.h)
    target_compile_definitions(OpenToonz PRIVATE BUILD_SEEXPR_TESTS)
    target_compile_definitions(toonzlib PRIVATE BUILD_SEEXPR_TESTS)
    add_test(NAME seexpr_native_application
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../../../ci-scripts/seexpr/native_ui_test.py"
            "$<TARGET_FILE:OpenToonz>"
            "${CMAKE_CURRENT_SOURCE_DIR}/../../../stuff"
            --output "${CMAKE_BINARY_DIR}/seexpr-native-output.txt"
            --windows-crash-debugger)
    set_tests_properties(seexpr_native_application PROPERTIES TIMEOUT 360)
endif()

if(WIN32)
    target_sources(OpenToonz PRIVATE
        recorder/otdevrecorder.cpp
        recorder/otdevrecorder.h
        recorder/otdevrecorderapp.cpp)
    target_link_libraries(OpenToonz user32 gdi32)
    set(GROUNDZERO_RECORDER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../recorder-encoder"
        CACHE PATH "Directory containing the standalone Screen Recorder encoder and notices")
    if(EXISTS "${GROUNDZERO_RECORDER_DIR}/ffmpeg.exe")
        add_custom_command(TARGET OpenToonz POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${GROUNDZERO_RECORDER_DIR}" "$<TARGET_FILE_DIR:OpenToonz>/otdev-recorder"
            VERBATIM)
    else()
        message(STATUS "Screen Recorder needs otdev-recorder/ffmpeg.exe beside the application to record")
    endif()
endif()
# The application directly consumes both geometry services. Explicit targets
# also propagate their headers when macOS links toonzlib by its file path.
target_link_libraries(OpenToonz otglb otam otexrdocument)

add_dependencies(OpenToonz otlut)
