/**
 * @file ClipWatch.h
 * @brief Application-wide includes for ClipWatch.
 */

#pragma once

#include "Resource.h"
#include <windows.h>

/// Current instance handle.
extern HINSTANCE hInst;

/**
 * @brief Message handler for the About dialog box.
 */
INT_PTR CALLBACK About(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam);
