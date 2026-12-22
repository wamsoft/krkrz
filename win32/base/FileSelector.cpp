//---------------------------------------------------------------------------
/*
	TVP2 ( T Visual Presenter 2 )  A script authoring tool
	Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

	See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// File Selector dialog box
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include <cderr.h>
#include <commdlg.h>
#include <shobjidl.h>   // IFileOpenDialog (selectDirectory)
#include <shlobj.h>     // SHCreateItemFromParsingName
#include <thread>       // selectFile / selectDirectory を STA スレッドで実行
#include <string>
#include <vector>
#include <functional>

#include "MsgIntf.h"
#include "StorageImpl.h"
#include "WindowImpl.h"
#include "SysInitIntf.h"
#include "DebugIntf.h"
#include "StorageIntf.h"  // TVPNormalizeStorageName / TVPGetLocalName
#include "FileSelector.h"

#include "TVPScreen.h"


//---------------------------------------------------------------------------
// TVPSelectFile related
//---------------------------------------------------------------------------
#define TVP_OLD_OFN_STRUCT_SIZE 76
//---------------------------------------------------------------------------
static tjs_int TVPLastScreenWidth = 0;
static tjs_int TVPLastScreenHeight = 0;
static tjs_int TVPLastOFNLeft = -30000;
static tjs_int TVPLastOFNTop = -30000;
static UINT_PTR APIENTRY TVPOFNHookProc(HWND hdlg, UINT uiMsg, WPARAM wParam,
	LPARAM lParam)
{
	if(uiMsg == WM_INITDIALOG)
	{
		int left, top;
		HWND parent = GetParent(hdlg);
		if((TVPLastOFNLeft == -30000 && TVPLastOFNTop == -30000) ||
			TVPLastScreenWidth != tTVPScreen::GetWidth() || TVPLastScreenHeight != tTVPScreen::GetHeight() )
		{
			// center the window
			RECT rect;
			GetWindowRect(parent, &rect);
			left = ((tTVPScreen::GetWidth() - rect.right + rect.left) / 2);
			top = ((tTVPScreen::GetHeight() - rect.bottom + rect.top) / 3);
		}
		else
		{
			// set last position
			left = TVPLastOFNLeft;
			top = TVPLastOFNTop;
		}

		TVPLastScreenWidth = tTVPScreen::GetWidth();
		TVPLastScreenHeight = tTVPScreen::GetHeight();

		SetWindowPos(parent, 0,
			left,
			top,
			0, 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOZORDER);
	}
	else if(uiMsg == WM_DESTROY ||
		(uiMsg == WM_NOTIFY && ((OFNOTIFY*)lParam)->hdr.code == CDN_FILEOK))
	{
		HWND parent = GetParent(hdlg);
		RECT rect;
		GetWindowRect(parent, &rect);
		TVPLastOFNLeft = rect.left;
		TVPLastOFNTop = rect.top;
	}
	return 0;
}
//---------------------------------------------------------------------------
static void TVPPushFilterPair(std::vector<tjs_string> &filters, tjs_string filter)
{
	tjs_string::size_type vpos = filter.find_first_of(TJS_W("|"));
	if( vpos != tjs_string::npos )
	{
		tjs_string name = filter.substr(0, vpos);
		tjs_string wild = filter.c_str() + vpos+1;
		filters.push_back(name);
		filters.push_back(wild);
	}
	else
	{
		filters.push_back(filter);
		filters.push_back(filter);
	}
}
//---------------------------------------------------------------------------
//---------------------------------------------------------------------------
// モダンなファイル選択ダイアログ (IFileOpenDialog / IFileSaveDialog) を STA スレッドで出す
//
// IFileDialog::Show は STA を要求するが、エンジンのメインスレッドは WIC / D3D 等で MTA に
// なっていることがあるため、専用の STA スレッドで出す。
// - ダイアログの親は、その STA スレッドで作る見えないウィンドウにする。これを作業中の
//   ウィンドウ (アクティブなウィンドウ) の中央に置くので、ダイアログはその近くに出る
//   (メインスレッドのウィンドウを親にすると、親の無効化がスレッドをまたいでデッドロックする)
// - 待つあいだはメインスレッドのウィンドウを無効にしてモーダルにし、メッセージを回す
//   (止めたままだと各ウィンドウが「応答なし」になる)
//---------------------------------------------------------------------------
static BOOL CALLBACK TVPCollectEnabledThreadWindows(HWND hwnd, LPARAM lparam)
{
	if( ::IsWindowVisible(hwnd) && ::IsWindowEnabled(hwnd) )
		reinterpret_cast<std::vector<HWND>*>(lparam)->push_back(hwnd);
	return TRUE;
}
static void TVPRunModalOnStaThread(const std::function<void(HWND owner)> &body)
{
	// ダイアログを出す位置 (作業中のウィンドウの中央)
	HWND active = ::GetActiveWindow();
	if( active == NULL || !::IsWindowVisible(active) ) {
		active = TVPGetModalWindowOwnerHandle();
		if( active == INVALID_HANDLE_VALUE ) active = NULL;
	}
	POINT center = { 0, 0 };
	RECT ar;
	if( active != NULL && ::GetWindowRect(active, &ar) ) {
		center.x = (ar.left + ar.right) / 2;
		center.y = (ar.top + ar.bottom) / 2;
	} else {
		center.x = ::GetSystemMetrics(SM_CXSCREEN) / 2;
		center.y = ::GetSystemMetrics(SM_CYSCREEN) / 2;
	}

	// メインスレッドのウィンドウを無効にする (モーダル)
	std::vector<HWND> disabled;
	::EnumThreadWindows(::GetCurrentThreadId(), (WNDENUMPROC)TVPCollectEnabledThreadWindows, reinterpret_cast<LPARAM>(&disabled));
	for( HWND h : disabled ) ::EnableWindow(h, FALSE);

	std::thread worker([&]() {
		HRESULT hrco = ::CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
		bool couninit = SUCCEEDED(hrco);
		HWND owner = ::CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP,
			center.x, center.y, 1, 1, NULL, NULL, ::GetModuleHandleW(NULL), NULL);
		body(owner);
		if( owner ) ::DestroyWindow(owner);
		if( couninit ) ::CoUninitialize();
	});

	// 終わるまでメッセージを回す
	HANDLE th = worker.native_handle();
	bool quit = false;
	WPARAM quitCode = 0;
	for(;;) {
		DWORD r = ::MsgWaitForMultipleObjects(1, &th, FALSE, INFINITE, QS_ALLINPUT);
		if( r == WAIT_OBJECT_0 || r == WAIT_FAILED ) break;
		MSG msg;
		while( ::PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE) ) {
			if( msg.message == WM_QUIT ) { quit = true; quitCode = msg.wParam; continue; }
			::TranslateMessage(&msg);
			::DispatchMessageW(&msg);
		}
	}
	worker.join();

	for( HWND h : disabled ) if( ::IsWindow(h) ) ::EnableWindow(h, TRUE);
	if( active != NULL && ::IsWindow(active) ) ::SetForegroundWindow(active);
	if( quit ) ::PostQuitMessage((int)quitCode);
}
//---------------------------------------------------------------------------
// params から読んだファイル選択の設定
struct tTVPFileDialogParams
{
	bool save = false;
	std::vector<std::wstring> filterNames, filterSpecs;
	int filterIndex = 0;          // OPENFILENAME と同じ 1 始まり (0 = 指定なし)
	std::wstring folder, fileName, title, defaultExt;
};
static void TVPReadFileDialogParams(iTJSDispatch2 *params, tTVPFileDialogParams &fp)
{
	tTJSVariant val;
	if( TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("save"), 0, &val, params)) )
		fp.save = val.operator bool();

	std::vector<tjs_string> filterlist;
	if( TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("filter"), 0, &val, params)) ) {
		if( val.Type() != tvtObject ) {
			TVPPushFilterPair(filterlist, ttstr(val).AsStdString());
		} else {
			iTJSDispatch2 *array = val.AsObjectNoAddRef();
			tTJSVariant tmp;
			tjs_int count = 0;
			if( TJS_SUCCEEDED(array->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("count"), 0, &tmp, array)) )
				count = tmp;
			for( tjs_int i = 0; i < count; i++ )
				if( TJS_SUCCEEDED(array->PropGetByNum(TJS_MEMBERMUSTEXIST, i, &tmp, array)) )
					TVPPushFilterPair(filterlist, ttstr(tmp).AsStdString());
		}
	}
	for( size_t i = 0; i + 1 < filterlist.size(); i += 2 ) {
		fp.filterNames.push_back((const wchar_t*)filterlist[i].c_str());
		fp.filterSpecs.push_back((const wchar_t*)filterlist[i + 1].c_str());
	}
	if( TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("filterIndex"), 0, &val, params)) )
		fp.filterIndex = (tjs_int)val;

	if( TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("initialDir"), 0, &val, params)) ) {
		ttstr lname(val);
		if( !lname.IsEmpty() ) {
			lname = TVPNormalizeStorageName(lname);
			TVPGetLocalName(lname);
			fp.folder = (const wchar_t*)lname.c_str();
		}
	}
	// name はファイル名だけのこともフルパスのこともある。フルパスならフォルダも初期値にする
	if( TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("name"), 0, &val, params)) ) {
		ttstr lname(val);
		if( !lname.IsEmpty() ) {
			lname = TVPNormalizeStorageName(lname);
			TVPGetLocalName(lname);
			std::wstring n = (const wchar_t*)lname.c_str();
			size_t sep = n.find_last_of(L"\\/");
			if( sep != std::wstring::npos ) {
				std::wstring dir = n.substr(0, sep);
				DWORD attr = ::GetFileAttributesW(dir.c_str());
				if( attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) )
					fp.folder = dir;
				fp.fileName = n.substr(sep + 1);
			} else {
				fp.fileName = n;
			}
		}
	}
	if( TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("title"), 0, &val, params)) )
		fp.title = (const wchar_t*)ttstr(val).c_str();
	if( TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("defaultExt"), 0, &val, params)) ) {
		std::wstring e = (const wchar_t*)ttstr(val).c_str();
		while( !e.empty() && e[0] == L'.' ) e.erase(0, 1);
		fp.defaultExt = e;
	}
}
//---------------------------------------------------------------------------
// モダンなダイアログで選ぶ。ダイアログを作れなかったら *shown を偽にする
static bool TVPSelectFileModern(iTJSDispatch2 *params, bool *shown)
{
	tTVPFileDialogParams fp;
	TVPReadFileDialogParams(params, fp);

	bool created = false, selected = false;
	std::wstring resultPath;
	UINT resultType = 0;

	TVPRunModalOnStaThread([&](HWND owner) {
		IFileDialog *dlg = NULL;
		HRESULT hr = ::CoCreateInstance(fp.save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog,
			NULL, CLSCTX_INPROC_SERVER, fp.save ? IID_IFileSaveDialog : IID_IFileOpenDialog, (void**)&dlg);
		if( FAILED(hr) || !dlg ) return;
		created = true;

		DWORD opts = 0;
		dlg->GetOptions(&opts);
		opts |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST;
		opts |= fp.save ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST;
		dlg->SetOptions(opts);

		if( !fp.filterNames.empty() ) {
			std::vector<COMDLG_FILTERSPEC> specs(fp.filterNames.size());
			for( size_t i = 0; i < specs.size(); i++ ) {
				specs[i].pszName = fp.filterNames[i].c_str();
				specs[i].pszSpec = fp.filterSpecs[i].c_str();
			}
			dlg->SetFileTypes((UINT)specs.size(), specs.data());
			if( fp.filterIndex > 0 && fp.filterIndex <= (int)specs.size() )
				dlg->SetFileTypeIndex((UINT)fp.filterIndex);
		}
		if( !fp.title.empty() ) dlg->SetTitle(fp.title.c_str());
		if( !fp.defaultExt.empty() ) dlg->SetDefaultExtension(fp.defaultExt.c_str());
		if( !fp.folder.empty() ) {
			IShellItem *psi = NULL;
			if( SUCCEEDED(::SHCreateItemFromParsingName(fp.folder.c_str(), NULL, IID_PPV_ARGS(&psi))) && psi ) {
				dlg->SetFolder(psi);
				psi->Release();
			}
		}
		if( !fp.fileName.empty() ) dlg->SetFileName(fp.fileName.c_str());

		if( SUCCEEDED(dlg->Show(owner)) ) {
			IShellItem *item = NULL;
			if( SUCCEEDED(dlg->GetResult(&item)) && item ) {
				PWSTR pszPath = NULL;
				if( SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath ) {
					resultPath = pszPath;
					selected = true;
					::CoTaskMemFree(pszPath);
				}
				item->Release();
			}
			dlg->GetFileTypeIndex(&resultType);
		}
		dlg->Release();
	});

	*shown = created;
	if( selected ) {
		tTJSVariant val = (tjs_int)resultType;
		params->PropSet(TJS_MEMBERENSURE, TJS_W("filterIndex"), 0, &val, params);
		val = TVPNormalizeStorageName(ttstr((const tjs_char*)resultPath.c_str()));
		params->PropSet(TJS_MEMBERENSURE, TJS_W("name"), 0, &val, params);
	}
	return selected;
}
//---------------------------------------------------------------------------
static bool TVPSelectFileLegacy(iTJSDispatch2 *params);
bool TVPSelectFile(iTJSDispatch2 *params)
{
	bool shown = false;
	bool result = TVPSelectFileModern(params, &shown);
	if( shown ) return result;
	// モダンなダイアログを作れない環境では従来のダイアログ
	return TVPSelectFileLegacy(params);
}
//---------------------------------------------------------------------------
// 従来のファイル選択ダイアログ (GetOpenFileName / GetSaveFileName)
static bool TVPSelectFileLegacy(iTJSDispatch2 *params)
{
	// show open dialog box
	// NOTE: currently this only shows ANSI version of file open dialog.
	tTJSVariant val;
	tjs_char* filter = NULL;
	tjs_char* filename = NULL;
	tjs_string initialdir;
	tjs_string title;
	tjs_string defaultext;
	BOOL result;

	try
	{
		// prepare OPENFILENAME structure

		OPENFILENAME ofn;
		memset(&ofn, 0, sizeof(ofn));
		ofn.lStructSize = sizeof(ofn);
		ofn.hwndOwner = TVPGetModalWindowOwnerHandle();
		if( ofn.hwndOwner == INVALID_HANDLE_VALUE ) {
			ofn.hwndOwner = NULL;
		}
		ofn.hInstance = NULL;

		// set application window position to current window position
		

		// get filter
		ofn.lpstrFilter = NULL;

		if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("filter"), 0,
			&val, params)))
		{
			std::vector<tjs_string> filterlist;
			if(val.Type() != tvtObject)
			{
				TVPPushFilterPair(filterlist, ttstr(val).AsStdString());
			}
			else
			{
				iTJSDispatch2 * array = val.AsObjectNoAddRef();
				tjs_int count;
				tTJSVariant tmp;
				if(TJS_SUCCEEDED(array->PropGet(TJS_MEMBERMUSTEXIST,
					TJS_W("count"), 0, &tmp, array)))
					count = tmp;
				else
					count = 0;

				for(tjs_int i = 0; i < count; i++)
				{
					if(TJS_SUCCEEDED(array->PropGetByNum(TJS_MEMBERMUSTEXIST,
						i, &tmp, array)))
					{
						TVPPushFilterPair(filterlist, ttstr(tmp).AsStdString());
					}
				}
			}

			// create filter buffer
			tjs_int bufsize = 2;
			for(std::vector<tjs_string>::iterator i = filterlist.begin(); i != filterlist.end(); i++)
			{
				bufsize += (tjs_int)(i->length() + 1);
			}

			filter = new tjs_char[bufsize];

			tjs_char* p = filter;
			for(std::vector<tjs_string>::iterator i = filterlist.begin(); i != filterlist.end(); i++)
			{
				TJS_strcpy(p, i->c_str());
				p += i->length() + 1;
			}
			*(p++) = 0;
			*(p++) = 0;

			ofn.lpstrFilter = (const wchar_t*)filter;
		}

		ofn.lpstrCustomFilter = NULL;
		ofn.nMaxCustFilter = 0;

		if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("filterIndex"), 0, &val, params)))
			ofn.nFilterIndex = (tjs_int)val;
		else
			ofn.nFilterIndex = 0;

		// filenames
		filename = new tjs_char[MAX_PATH + 1];
 		filename[0] = 0;

		if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("name"), 0, &val, params)))
		{
			ttstr lname(val);
			if(!lname.IsEmpty())
			{
				lname = TVPNormalizeStorageName(lname);
				TVPGetLocalName(lname);
				tjs_string name = lname.AsStdString();
				TJS_strncpy(filename, name.c_str(), MAX_PATH);
				filename[MAX_PATH] = 0;
			}
		}

		ofn.lpstrFile = (wchar_t*)filename;
		ofn.nMaxFile = MAX_PATH + 1;
		ofn.lpstrFileTitle = NULL;
		ofn.nMaxFileTitle = 0;

		// initial dir
		ofn.lpstrInitialDir = NULL;
		if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("initialDir"), 0, &val, params)))
		{
			ttstr lname(val);
			if(!lname.IsEmpty())
			{
				lname = TVPNormalizeStorageName(lname);
				TVPGetLocalName(lname);
				initialdir = lname.AsStdString();
				ofn.lpstrInitialDir = (const wchar_t*)initialdir.c_str();
			}
		}
	
		// title
		if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("title"), 0, &val, params)))
		{
			title = ttstr(val).AsStdString();
			ofn.lpstrTitle = (const wchar_t*)title.c_str();
		}
		else
		{
			ofn.lpstrTitle = NULL;
		}

		// flags
		bool issave = false;
		if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("save"), 0, &val, params)))
			issave = val.operator bool();

		ofn.Flags = OFN_ENABLEHOOK|OFN_EXPLORER|OFN_NOCHANGEDIR|
			OFN_PATHMUSTEXIST|OFN_HIDEREADONLY|OFN_ENABLESIZING;


		if(!issave)
			ofn.Flags |= OFN_FILEMUSTEXIST;
		else
			ofn.Flags |= OFN_OVERWRITEPROMPT;

		// default extension
		if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("defaultExt"), 0, &val, params)))
		{
			defaultext = ttstr(val).AsStdString();
			ofn.lpstrDefExt = (const wchar_t*)defaultext.c_str();
		}
		else
		{
			ofn.lpstrDefExt = NULL;
		}

		// hook proc
		ofn.lpfnHook = TVPOFNHookProc;

		// show dialog box
		if(!issave)
			result = GetOpenFileName(&ofn);
		else
			result = GetSaveFileName(&ofn);


		if(!result && CommDlgExtendedError() == CDERR_STRUCTSIZE)
		{
			// for old windows
			// set lStructSize to old Windows' structure size
			ofn.lStructSize = TVP_OLD_OFN_STRUCT_SIZE;
			if(!issave)
				result = GetOpenFileName(&ofn);
			else
				result = GetSaveFileName(&ofn);
		}

		if(result)
		{
			// returns some informations

			// filter index
			val = (tjs_int)ofn.nFilterIndex;
			params->PropSet(TJS_MEMBERENSURE, TJS_W("filterIndex"), 0, &val, params);

			// file name
			val = TVPNormalizeStorageName(ttstr(filename));
			params->PropSet(TJS_MEMBERENSURE, TJS_W("name"), 0, &val, params);
		}

	}
	catch(...)
	{
		if(filter) delete [] filter;
		if(filename) delete [] filename;
		throw;
	}

	delete [] filter;
	delete [] filename;

	return 0!=result;
}
//---------------------------------------------------------------------------
// TVPSelectDirectory : フォルダ選択モーダルダイアログ (Storages.selectDirectory)
//   params は %[ name, title, window, rootDir ] の辞書。選択されると params["name"]
//   に正規化パスを書き戻し true を返す。キャンセル時は false。
//   モダンな IFileOpenDialog (FOS_PICKFOLDERS) を使用。
//---------------------------------------------------------------------------
bool TVPSelectDirectory(iTJSDispatch2 *params)
{
	tTJSVariant val;

	// タイトル
	std::wstring wtitle;
	if( TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("title"), 0, &val, params))
		&& val.Type() != tvtVoid )
		wtitle = (const wchar_t*)((ttstr)val).c_str();

	// 初期フォルダ (name 優先、無ければ rootDir)
	std::wstring winitial;
	if( TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("name"), 0, &val, params))
		&& val.Type() == tvtString && !val.NormalCompare(ttstr(TJS_W(""))) )
	{
		ttstr n = TVPNormalizeStorageName(val.AsStringNoAddRef());
		TVPGetLocalName(n);
		winitial = (const wchar_t*)n.c_str();
	}
	else if( TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("rootDir"), 0, &val, params))
		&& val.Type() == tvtString && !val.NormalCompare(ttstr(TJS_W(""))) )
	{
		ttstr n = TVPNormalizeStorageName(val.AsStringNoAddRef());
		TVPGetLocalName(n);
		winitial = (const wchar_t*)n.c_str();
	}

	std::wstring resultPath;
	bool selected = false;

	// STA スレッドで出す (TVPRunModalOnStaThread の説明を参照)
	TVPRunModalOnStaThread([&](HWND owner) {
		IFileOpenDialog *dlg = NULL;
		if( SUCCEEDED(::CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
			IID_PPV_ARGS(&dlg))) && dlg )
		{
			DWORD opts = 0;
			dlg->GetOptions(&opts);
			dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);

			if( !wtitle.empty() )
				dlg->SetTitle(wtitle.c_str());

			if( !winitial.empty() )
			{
				IShellItem *psi = NULL;
				if( SUCCEEDED(::SHCreateItemFromParsingName(winitial.c_str(),
					NULL, IID_PPV_ARGS(&psi))) && psi )
				{
					dlg->SetFolder(psi);
					psi->Release();
				}
			}

			if( SUCCEEDED(dlg->Show(owner)) )
			{
				IShellItem *item = NULL;
				if( SUCCEEDED(dlg->GetResult(&item)) && item )
				{
					PWSTR pszPath = NULL;
					if( SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath )
					{
						resultPath = pszPath;
						selected = true;
						::CoTaskMemFree(pszPath);
					}
					item->Release();
				}
			}
			dlg->Release();
		}
	});

	if( selected )
	{
		ttstr path((const tjs_char*)resultPath.c_str());
		path = TVPNormalizeStorageName(path);
		tTJSVariant nv(path);
		params->PropSet(TJS_MEMBERENSURE, TJS_W("name"), NULL, &nv, params);
	}
	return selected;
}
//---------------------------------------------------------------------------






