# Copyright (c) 2026 Giovanni Muzio (Kesson)
# SPDX-License-Identifier: MIT
"""Saves the plugin's example assets through the editor so their Content Browser thumbnails are rendered.

A package saved outside the editor's own save path (a rename or the SpoutExampleAsset commandlet) loses its
thumbnail, and the Content Browser then shows a plain class icon until the asset is loaded. Only the full editor
renders thumbnails, so run this there after such a change, either from the Output Log's Python console or with:

    UnrealEditor.exe <Project>.uproject -ExecutePythonScript="<path>/RefreshExampleThumbnails.py" -unattended -nosplash

which closes the editor afterwards. It needs the Python Editor Script Plugin and saves the assets in place.
"""
import unreal

ASSETS = (
    "/SpoutPlugin/Examples/BP_SpoutSenderExample",
    "/SpoutPlugin/Examples/BP_SpoutReceiverExample",
    "/SpoutPlugin/Examples/RT_SpoutSenderExample",
    "/SpoutPlugin/Examples/RT_SpoutReceiverExample",
    "/SpoutPlugin/Materials/M_SpoutMaterial",
    "/SpoutPlugin/Materials/M_SpoutDisplayUnlit",
    "/SpoutPlugin/Materials/T_SpoutDisplayDefault",
)


def refresh():
    failed = []
    for path in ASSETS:
        asset = unreal.load_asset(path)
        if asset is None or not unreal.EditorAssetLibrary.save_loaded_asset(asset, only_if_is_dirty=False):
            failed.append(path)
    if failed:
        unreal.log_error("RefreshExampleThumbnails: not saved: " + ", ".join(failed))
    else:
        unreal.log("RefreshExampleThumbnails: saved %d assets" % len(ASSETS))


refresh()
