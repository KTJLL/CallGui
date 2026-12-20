#include <windowsx.h>
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <tlhelp32.h>
#include <cwchar>
#include <malloc.h>
#include <ntsecapi.h>
#include <psapi.h>
#include <time.h>

#include "defines.h"
#include "main.h"

HANDLE hSys = INVALID_HANDLE_VALUE;
HWND hThreadWnd, hMainWnd, hHandleWnd, hWindowWnd, hModuleWnd, hInfoTextWnd;
ULONG64 dwCurrentPID = 0;
/*HFONT Font = CreateFont(-9, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "MS Shell Dlg");*/
HFONT Font = CreateFont(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                        DEFAULT_PITCH | FF_DONTCARE, "Sim Sun");

ULONG64 GetDwordByISelectItem(HWND hwnd, int iSelectItem, int iSubItem) {
	CHAR szPID[260];
	LVITEM lvi = {0};
	lvi.mask = LVIF_TEXT;
	lvi.iItem = iSelectItem;
	lvi.iSubItem = iSubItem;
	lvi.pszText = szPID;
	lvi.cchTextMax = 260 * sizeof(CHAR);
	SendMessage(hwnd, LVM_GETITEM, 0, (LPARAM)&lvi);
	ULONG64 dwPID;
	sscanf(szPID, "%lld", &dwPID);
	return dwPID;
}

ULONG64 Get64ByScannerISelectItem(HWND hwnd, int iSelectItem, int iSubItem, LPCSTR ScannerFormat) {
	CHAR String[260];
	LVITEM lvi = {0};
	lvi.mask = LVIF_TEXT;
	lvi.iItem = iSelectItem;
	lvi.iSubItem = iSubItem;
	lvi.pszText = String;
	lvi.cchTextMax = 260 * sizeof(CHAR);
	SendMessage(hwnd, LVM_GETITEM, 0, (LPARAM)&lvi);
	ULONG64 Data = 0;
	sscanf(String, ScannerFormat, &Data);
	return Data;
}

void ShowTabPage(HWND hTab, int sel)
{
    int n = TabCtrl_GetItemCount(hTab);
    for (int i=0;i<n;i++) {
        TCITEM tie = { 0 };
        tie.mask = TCIF_PARAM;
        if (TabCtrl_GetItem(hTab, i, &tie))
            ShowWindow((HWND)tie.lParam, i == sel ? SW_SHOW : SW_HIDE);
    }
}

BOOL ShowMenu(HWND hwnd, HMENU hMenu, LPARAM lParam) {
	LPNMHDR pNmh = (LPNMHDR)(lParam);
	LPNMITEMACTIVATE pia = (LPNMITEMACTIVATE)lParam;
	POINT point = pia->ptAction;
	ClientToScreen(pNmh->hwndFrom, &point);

	DWORD command = TrackPopupMenuEx(hMenu, TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, \
	                                 point.x, point.y, hwnd, NULL);
	DestroyMenu(hMenu);

	if (command) {
		SendMessage(hwnd, WM_COMMAND, MAKEWPARAM(command, 0), 0);
	}
	return TRUE;
}

BOOL ShowWindowWithLock(HWND hwndCur, HWND hwndTar, LPCSTR masterName, LPCSTR subName, HWND hwndListView, INT iSelectItem, INT itemIndex) {
	if (iSelectItem == -1) return FALSE;
	ULONG64 dwID = GetDwordByISelectItem(hwndListView, iSelectItem, itemIndex);
	if (!dwID) return FALSE;

	SendMessage(hwndTar, UM_INITTHREADS, 0, dwID);
	ShowWindow(hwndTar, SW_SHOW);
	EnableWindow(hwndCur, FALSE);
	SetForegroundWindow(hwndTar);
	CHAR Full[MAX_PATH];
	/*snprintf(temp1, sizeof(temp1), "[%lld]的", dwID);
	strcpy(Full, name1);
	strcat(Full, temp1);
	strcat(Full, name2);
	strcat(Full, "信息");*/
	snprintf(Full, sizeof(Full), "%s[%lld]的%s信息", masterName, dwID, subName);
	SetWindowText(hwndTar, Full);
	return TRUE;
}

BOOL GetProcessFullImageName(HANDLE hProcess, _QueryFullProcessImageNameA QueryFullProcessImageNameA, LPSTR ImagePath, DWORD dwSize) {
	BOOL bOldImage = !QueryFullProcessImageNameA;
	ZeroMemory(ImagePath, MAX_PATH);
	if (bOldImage) {
		if (!GetModuleFileNameExA(hProcess, NULL, ImagePath, MAX_PATH * sizeof(WCHAR))) {
			return FALSE;
		}
	} else {
		QueryFullProcessImageNameA(hProcess, 0, ImagePath, &dwSize);
	}
	return TRUE;
}

BOOL AddProcessImageList(HIMAGELIST hImageList, HANDLE hProcess, _QueryFullProcessImageNameA QueryFullProcessImageNameA, LPSTR ImagePath) {
	HICON SmallIcon;
	/*DWORD dwSize = MAX_PATH;
	CHAR ImagePath[MAX_PATH];*/

	if (!hProcess) {
		SmallIcon = LoadIconA(NULL, IDI_APPLICATION);
		//ImageList_ReplaceIcon(hImageList, index, SmallIcon);
		ImageList_AddIcon(hImageList, SmallIcon);
		//SendMessageW(hwndListView, LVM_INSERTITEMW, 0, (LPARAM)&lviw);
	} else {
		SmallIcon = NULL;
		//GetProcessFullImageName(hProcess, QueryFullProcessImageNameA, ImagePath, dwSize);
		ExtractIconExA(ImagePath, 0, NULL, &SmallIcon, 1);
		if (!SmallIcon) {
			/*CHAR Buffer[MAX_PATH];
			snprintf(Buffer, sizeof(Buffer), "%ld  %s", GetLastError(), ImagePath);
			MessageBox(NULL, Buffer, "2", MB_OK);*/
			SmallIcon = LoadIconA(NULL, IDI_APPLICATION);
		}
		ImageList_AddIcon(hImageList, SmallIcon);
		//ImageList_ReplaceIcon(hImageList, index, SmallIcon);
		//SendMessageW(hwndListView, LVM_INSERTITEMW, 0, (LPARAM)&lviw);
	}
	return TRUE;
}

BOOL QueryProcess(HWND hwndListView) {
	clock_t time = clock();
	printf("[ INFO ] Start process query\n");
	ULONG64 size = sizeof(QUERY_PROCESS_INFORMATION) + sizeof(PROCESS_INFO) * 1023;
	PQUERY_PROCESS_INFORMATION pQpin = (PQUERY_PROCESS_INFORMATION)malloc(size);
	DWORD dwReturn;
	ShowWindow(hwndListView, SW_HIDE);
	SendMessage(hwndListView, LVM_DELETEALLITEMS, 0, 0);
	LVITEM lvi;
	lvi.mask = LVIF_TEXT;
	lvi.iItem = 0;
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_PROCESS, NULL, 0, (PVOID)pQpin, size, &dwReturn, NULL)) {
		free(pQpin);
		SetWindowText(hInfoTextWnd, "进程: 0");
		ShowWindow(hwndListView, SW_SHOW);
		printf("[ ERROR ] Cannot communicate with the driver! Use %.0f ms\n", difftime(clock(), time));
		return FALSE;
	}
	LVITEMW lviw;
	lviw.mask = LVIF_TEXT | LVIF_IMAGE;
	lviw.iItem = 0;
	lviw.iSubItem = 0;
	lviw.iImage = 0;
	HIMAGELIST hImageList = (HIMAGELIST)SendMessage(hwndListView, LVM_GETIMAGELIST, LVSIL_SMALL, 0);
	if (hImageList) {
		ImageList_Destroy(hImageList);
	}
	hImageList = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 2, 0);
	SendMessage(hwndListView, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)hImageList);
	CHAR Buffer[260];
	USHORT index = 0;
	HMODULE hExe = NULL;
	HANDLE hProcess;
	CHAR ImagePath[MAX_PATH];
	HICON SmallIcon;
	DWORD dwSize;
	//ImageList_SetImageCount(hImageList, pQpin->numberOfProcess);
	_QueryFullProcessImageNameA QueryFullProcessImageNameA = (_QueryFullProcessImageNameA)GetProcAddress(GetModuleHandle("kernel32.dll"), "QueryFullProcessImageNameA");
	/*BOOL bOldImage = FALSE;
	if (!QueryFullProcessImageNameA){
		bOldImage = TRUE;
	}*/
	while (index < pQpin->numberOfProcess) {
		lviw.pszText = pQpin->ProcessInformation[index].imageName;	// 映像名称+小图标
		hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pQpin->ProcessInformation[index].dwPID);
		GetProcessFullImageName(hProcess, QueryFullProcessImageNameA, ImagePath, MAX_PATH);
		AddProcessImageList(hImageList, hProcess, QueryFullProcessImageNameA, ImagePath);
		SendMessageW(hwndListView, LVM_INSERTITEMW, 0, (LPARAM)&lviw);
		CloseHandle(hProcess);

		lvi.iSubItem = 1;	// PID
		snprintf(Buffer, sizeof(Buffer), "%ld", pQpin->ProcessInformation[index].dwPID);
		lvi.pszText = Buffer;
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		lvi.iSubItem ++;	// 父PID
		snprintf(Buffer, sizeof(Buffer), "%ld", pQpin->ProcessInformation[index].ParentPID);
		//lvi.pszText = Buffer;
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		lvi.iSubItem ++;	// 映像路径
		lvi.pszText = ImagePath;
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		lvi.iSubItem ++;	// EPROCESS
		snprintf(Buffer, sizeof(Buffer), "0x%016llX", pQpin->ProcessInformation[index].EProcessAddr);
		lvi.pszText = Buffer;
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		index++;
		lviw.iItem ++;
		lviw.iImage = lviw.iItem;
		lvi.iItem ++;
	}
	CHAR TextBuffer[MAX_PATH];
	snprintf(TextBuffer, sizeof(TextBuffer), "进程: %d", pQpin->numberOfProcess);
	SetWindowText(hInfoTextWnd, TextBuffer);
	free(pQpin);
	ShowWindow(hwndListView, SW_SHOW);
	printf("[ INFO ] Query process done! Use %.0f ms\n", difftime(clock(), time));
	return TRUE;
}

LRESULT CALLBACK mainWndProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam) {
	switch (Message) {
		case WM_NOTIFY: {
			LPNMHDR pNmh = (LPNMHDR)lParam;
			if (pNmh->idFrom == ID_TAB_CONTROL_MAIN && pNmh->code == TCN_SELCHANGE) {
				ShowWindow(GetWnd(ID_PAGE_PROCESS), SW_HIDE);
				ShowWindow(GetWnd(ID_PAGE_KERNELHOOK), SW_HIDE);
				HWND hwndTab = GetWnd(ID_TAB_CONTROL_MAIN);

				int iCurrentPage = (int)SendMessage(hwndTab, TCM_GETCURSEL, 0, 0);
				switch (ID_PAGE_BASE_MAIN + iCurrentPage) {
					case ID_PAGE_PROCESS: {
						QueryProcess(GetWnd(ID_PROCESS_LISTVIEW));
						break;
					}
					case ID_PAGE_KERNELHOOK: {
						SendMessage(GetWnd(ID_TAB_CONTROL_KERNELHOOK), TCM_SETCURSEL, 0, 0);
						QuerySSDTFunctions(GetWnd(ID_SSDT_LISTVIEW));
						break;
					}
				}
				//ShowWindow(GetDlgItem(hwnd, ID_PAGE_BASE_MAIN + iCurrentPage), SW_SHOW);
				ShowTabPage(hwndTab, iCurrentPage);
				break;
			}
			break;
		}

		case WM_DESTROY: {
			PostQuitMessage(0);
			break;
		}
		default:
			return DefWindowProc(hwnd, Message, wParam, lParam);
	}
	return 0;
}

BOOL QuerySSDTFunctions(HWND hwndListView) {
	//ULONG64 size = sizeof(ULONG64)*SSDT_NUMBERS;
	//PQUERY_SSDT_INFORMATION pQsin = (PQUERY_SSDT_INFORMATION)malloc(size);
	QUERY_SSDT_INFORMATION pQsin;
	DWORD dwReturn;
	DWORD64 ssdtnumbers = SSDT_NUMBERS;
	ShowWindow(hwndListView, SW_HIDE);
	SendMessage(hwndListView, LVM_DELETEALLITEMS, 0, 0);
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_SSDT_DATA, (PVOID)&ssdtnumbers, sizeof(DWORD64), (PVOID)&pQsin, sizeof(QUERY_SSDT_INFORMATION), &dwReturn, NULL)) {
		//free(pQsin);
		SetWindowText(hInfoTextWnd, "SSDT函数: 0 被挂钩函数: 0");
		ShowWindow(hwndListView, SW_SHOW);
		return FALSE;
	}
	LVITEM lvi;
	lvi.mask = LVIF_TEXT;
	lvi.iItem = 0;
	CHAR Buffer[260];
	USHORT index = 0;
	DWORD dwSize;
	USHORT hookedCount = 0;
	lvi.pszText = Buffer;
	while (index < SSDT_NUMBERS) {
		lvi.iSubItem = 0;
		snprintf(Buffer, sizeof(Buffer), "%d", index);
		SendMessage(hwndListView, LVM_INSERTITEM, 0, (LPARAM)&lvi);

		lvi.iSubItem ++;
		snprintf(Buffer, sizeof(Buffer), "Nt%s", ssdtfunc[index]);
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		lvi.iSubItem ++;
		snprintf(Buffer, sizeof(Buffer), "0x%016llX", OriginSSDTData[index]);
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		lvi.iSubItem ++;
		if (pQsin.Addrs[index] != OriginSSDTData[index]) {
			strcpy(Buffer, "ssdt hook");
			hookedCount ++;
		} else {
			strcpy(Buffer, "-");
		}
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		lvi.iSubItem ++;
		snprintf(Buffer, sizeof(Buffer), "0x%016llX", pQsin.Addrs[index]);
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		index++;
		lvi.iItem ++;
	}
	//free(pQsin);
	snprintf(Buffer, sizeof(Buffer), "SSDT函数: %d 被挂钩函数: %d", SSDT_NUMBERS, hookedCount);
	SetWindowText(hInfoTextWnd, Buffer);
	ShowWindow(hwndListView, SW_SHOW);
	return TRUE;
}

BOOL QuerySSSDTFunctions(HWND hwndListView) {
	QUERY_SSSDT_INFORMATION pQsin;
	DWORD dwReturn;
	DWORD64 sssdtnumbers = SSSDT_NUMBERS;
	ShowWindow(hwndListView, SW_HIDE);
	SendMessage(hwndListView, LVM_DELETEALLITEMS, 0, 0);
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_SSSDT_DATA, (PVOID)&sssdtnumbers, sizeof(DWORD64), (PVOID)&pQsin, sizeof(QUERY_SSSDT_INFORMATION), &dwReturn, NULL)) {
		SetWindowText(hInfoTextWnd, "SSSDT函数: 0 被挂钩函数: 0");
		ShowWindow(hwndListView, SW_SHOW);
		return FALSE;
	}
	LVITEM lvi;
	lvi.mask = LVIF_TEXT;
	lvi.iItem = 0;
	CHAR Buffer[260];
	USHORT index = 0;
	DWORD dwSize;
	USHORT hookedCount = 0;
	lvi.pszText = Buffer;
	while (index < SSSDT_NUMBERS) {
		lvi.iSubItem = 0;
		snprintf(Buffer, sizeof(Buffer), "%d", index);
		SendMessage(hwndListView, LVM_INSERTITEM, 0, (LPARAM)&lvi);

		lvi.iSubItem ++;
		snprintf(Buffer, sizeof(Buffer), "Nt%s", sssdtfunc[index]);
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		lvi.iSubItem ++;
		snprintf(Buffer, sizeof(Buffer), "0x%016llX", OriginSSSDTData[index]);
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		lvi.iSubItem ++;
		if (pQsin.Addrs[index] != OriginSSSDTData[index]) {
			strcpy(Buffer, "ssdt hook");
			hookedCount ++;
		} else {
			strcpy(Buffer, "-");
		}
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		lvi.iSubItem ++;
		snprintf(Buffer, sizeof(Buffer), "0x%016llX", pQsin.Addrs[index]);
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);
		//printf("Nt%s 0x%016llx\n", sssdtfunc[index], pQsin.Addrs[index]);
		index++;
		lvi.iItem ++;
		
	}
	//free(pQsin);
	snprintf(Buffer, sizeof(Buffer), "SSSDT函数: %d 被挂钩函数: %d", SSSDT_NUMBERS, hookedCount);
	SetWindowText(hInfoTextWnd, Buffer);
	ShowWindow(hwndListView, SW_SHOW);
	return TRUE;
}

BOOL QueryObjectHook(HWND hwndListView){
	//QUERY_OBJECT_TYPE_CALLBACK_INFORMATION pQoin;
	DWORD dwSize = sizeof(QUERY_OBJECT_TYPE_CALLBACK_INFORMATION) + 1023 * sizeof(CALLBACK_INFORMATION);
	PQUERY_OBJECT_TYPE_CALLBACK_INFORMATION pQoin = (PQUERY_OBJECT_TYPE_CALLBACK_INFORMATION)malloc(dwSize);

	DWORD dwReturn;
	ShowWindow(hwndListView, SW_HIDE);
	SendMessage(hwndListView, LVM_DELETEALLITEMS, 0, 0);
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_OBJECT_TYPE_CALLBACK, NULL, 0, (PVOID)pQoin, dwSize, &dwReturn, NULL)) {
		SetWindowText(hInfoTextWnd, "ObjectHook个数: 0 ObjectType_Callback个数: 0");
		ShowWindow(hwndListView, SW_SHOW);
		free(pQoin);
		return FALSE;
	}

	ULONG64 ObjectDataSize = sizeof(QUERY_OBJECT_TYPE_INFORMATION);
	PQUERY_OBJECT_TYPE_INFORMATION qOpin = (PQUERY_OBJECT_TYPE_INFORMATION)malloc(ObjectDataSize);
	if (!qOpin) return FALSE;
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_OBJECT_TYPE_DATA, NULL, 0, qOpin, ObjectDataSize, &dwReturn, NULL)) {
		free(qOpin);
		free(pQoin);
		return FALSE;
	}

	LVITEM lvi;
	lvi.mask = LVIF_TEXT;
	lvi.iItem = 0;
	CHAR Buffer[260];
	lvi.pszText = Buffer;
	memset(Buffer, 0, sizeof(Buffer));
	USHORT index = 0;
	while (index < pQoin->numberOfCallbacks) {
		for(int i=0;i<2;i++){
			ULONG64 Addr = (i == 0 ? pQoin->infos[index].PostCallback : pQoin->infos[index].PreCallback);
			if(!Addr){
				continue;
			}
			lvi.iSubItem = 0;
			strcpy(Buffer, "-");
			SendMessage(hwndListView, LVM_INSERTITEM, 0, (LPARAM)&lvi);

			lvi.iSubItem ++;
			snprintf(Buffer, sizeof(Buffer), "-");
			SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

			lvi.iSubItem ++;
			strcpy(Buffer, "ObjectType_Callback");
			SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

			lvi.iSubItem ++;
			snprintf(Buffer, sizeof(Buffer), "0x%016llX", Addr);
			SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

			lvi.iSubItem ++;
			snprintf(Buffer, sizeof(Buffer), "PsProcessType");
			SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

			index++;
			lvi.iItem ++;
		}
	}
	
	ULONG ObjectHookCount = 0;
	for (int index=0;index<42;index++){
		ULONG TargetObjectIndex = 0;
		for(int i=0;i<qOpin->numberOfObjectTypes;i++){
			if(wcscmp(procedureNames[index].ShortName, qOpin->infos[i].Name) == 0){
				TargetObjectIndex = i;
				break;
			}
		}

		for(int i=0;i<8;i++){
			if(!procedureVAs[index][i] && !qOpin->infos[TargetObjectIndex].ObjectProcedures[i]){
				continue;
			}

			if(!procedureNames[index].ProcedureName[i]){
				const char* DefaultProcedureName[8] = {
					"DumpProcedure", "OpenProcedure", "CloseProcedure", 
					"DeleteProcedure", "ParseProcedure", "SeDefaultMethod", 
					"QueryNameProcedure", "OkayToCloseProcedure"
				};
				strcpy(Buffer, DefaultProcedureName[i]);
			} else {
				strcpy(Buffer, procedureNames[index].ProcedureName[i]);
			}
			lvi.iSubItem = 0;
			SendMessage(hwndListView, LVM_INSERTITEM, 0, (LPARAM)&lvi);

			lvi.iSubItem ++;
			snprintf(Buffer, sizeof(Buffer), "0x%016llX", (ULONG64)procedureVAs[index][i]);
			SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

			lvi.iSubItem ++;
			ULONG64 CurProcedure = qOpin->infos[TargetObjectIndex].ObjectProcedures[i];
			if (CurProcedure == procedureVAs[index][i]) {
				strcpy(Buffer, "-");
			} else {
				strcpy(Buffer, "ObjectHook");
				ObjectHookCount ++;
			}
			SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

			lvi.iSubItem ++;
			snprintf(Buffer, sizeof(Buffer), "0x%016llX", CurProcedure);
			SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

			lvi.iSubItem ++;
			snprintf(Buffer, sizeof(Buffer), procedureNames[index].ObjectName);
			SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

			lvi.iItem ++;
		}
	}

	//free(pQsin);
	snprintf(Buffer, sizeof(Buffer), "ObjectHook个数: %d ObjectType_Callback个数: %d", ObjectHookCount, (ULONG)(ULONG64)pQoin->numberOfCallbacks);
	SetWindowText(hInfoTextWnd, Buffer);
	ShowWindow(hwndListView, SW_SHOW);

	free(qOpin);
	free(pQoin);
	return TRUE;
}

LRESULT CALLBACK WndPageSSDTProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam) {
	switch (Message) {
		case WM_NOTIFY: {
			LPNMHDR pNmh = (LPNMHDR)lParam;
			if (pNmh->idFrom == ID_SSDT_LISTVIEW && pNmh->code == NM_RCLICK) {
				HMENU hMenu = CreatePopupMenu();
				AppendMenu(hMenu, MF_STRING, MENU_REFRESH, "刷新");
				AppendMenu(hMenu, MF_SEPARATOR, 0, "");
				AppendMenu(hMenu, MF_STRING | MF_DISABLED, 0, "恢复");
				AppendMenu(hMenu, MF_STRING | MF_DISABLED, 0, "反汇编原始地址");
				AppendMenu(hMenu, MF_STRING | MF_DISABLED, 0, "反汇编当前地址");

				ShowMenu(hwnd, hMenu, lParam);
				break;
			}
			break;
		}
		case WM_COMMAND: {
			switch (LOWORD(wParam)) {
				case MENU_REFRESH: {
					HWND hSSDTListView = GetWnd(ID_SSDT_LISTVIEW);
					QuerySSDTFunctions(hSSDTListView);
					break;
				}
			}
			break;
		}
		default:
			return DefWindowProc(hwnd, Message, wParam, lParam);
			break;
	}
	return 0;
}

LRESULT CALLBACK WndPageSSSDTProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam) {
	switch (Message) {
		case WM_NOTIFY: {
			LPNMHDR pNmh = (LPNMHDR)lParam;
			if (pNmh->idFrom == ID_SSSDT_LISTVIEW && pNmh->code == NM_RCLICK) {
				HMENU hMenu = CreatePopupMenu();
				AppendMenu(hMenu, MF_STRING, MENU_REFRESH, "刷新");
				AppendMenu(hMenu, MF_SEPARATOR, 0, "");
				AppendMenu(hMenu, MF_STRING | MF_DISABLED, 0, "恢复");
				AppendMenu(hMenu, MF_STRING | MF_DISABLED, 0, "反汇编原始地址");
				AppendMenu(hMenu, MF_STRING | MF_DISABLED, 0, "反汇编当前地址");

				ShowMenu(hwnd, hMenu, lParam);
				break;
			}
			break;
		}
		case WM_COMMAND: {
			switch (LOWORD(wParam)) {
				case MENU_REFRESH: {
					HWND hSSSDTListView = GetWnd(ID_SSSDT_LISTVIEW);
					QuerySSSDTFunctions(hSSSDTListView);
					break;
				}
			}
			break;
		}
		default:
			return DefWindowProc(hwnd, Message, wParam, lParam);
			break;
	}
	return 0;
}

LRESULT CALLBACK WndPageObjectHook(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam) {
	switch (Message) {
		case WM_NOTIFY: {
			LPNMHDR pNmh = (LPNMHDR)lParam;
			if (pNmh->idFrom == ID_OBJHOOK_LISTVIEW && pNmh->code == NM_RCLICK) {
				HMENU hMenu = CreatePopupMenu();
				AppendMenu(hMenu, MF_STRING, MENU_REFRESH, "刷新");
				AppendMenu(hMenu, MF_SEPARATOR, 0, "");
				AppendMenu(hMenu, MF_STRING | MF_DISABLED, 0, "恢复");
				AppendMenu(hMenu, MF_STRING | MF_DISABLED, 0, "反汇编原始地址");
				AppendMenu(hMenu, MF_STRING | MF_DISABLED, 0, "反汇编当前地址");

				ShowMenu(hwnd, hMenu, lParam);
				break;
			}
			break;
		}
		case WM_COMMAND: {
			switch (LOWORD(wParam)) {
				case MENU_REFRESH: {
					HWND hObjectHookListView = GetWnd(ID_OBJHOOK_LISTVIEW);
					QueryObjectHook(hObjectHookListView);
					break;
				}
			}
			break;
		}
		default:
			return DefWindowProc(hwnd, Message, wParam, lParam);
			break;
	}
	return 0;
}

LRESULT CALLBACK WndPageKernelHookProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam) {
	switch (Message) {
		case WM_NOTIFY: {
			LPNMHDR pNmh = (LPNMHDR)lParam;
			if (pNmh->idFrom == ID_TAB_CONTROL_KERNELHOOK && pNmh->code == TCN_SELCHANGE) {
				HWND hwndTab = GetWnd(ID_TAB_CONTROL_KERNELHOOK);

				int iCurrentPage = (int)SendMessage(hwndTab, TCM_GETCURSEL, 0, 0);
				switch (iCurrentPage + ID_PAGE_BASE_KERNELHOOK) {
					case ID_PAGE_SSDT:
						QuerySSDTFunctions(GetWnd(ID_PAGE_SSDT));
						break;
					case ID_PAGE_SSSDT:
						QuerySSSDTFunctions(GetWnd(ID_SSSDT_LISTVIEW));
						break;
					case ID_PAGE_OBJHOOK:
						QueryObjectHook(GetWnd(ID_OBJHOOK_LISTVIEW));
						break;
					default:
						//TODO
						break;
				}
				ShowTabPage(hwndTab, iCurrentPage);
				break;
			}
			break;
		}
		default:
			return DefWindowProc(hwnd, Message, wParam, lParam);
			break;
	}
	return 0;
}

LRESULT CALLBACK WndPageProcessProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam) {
	/*if (Message == WM_COMMAND || Message == WM_CONTEXTMENU || Message == WM_NOTIFY) {
	    return mainWndProc(hwnd, Message, wParam, lParam);
	}*/
	switch (Message) {
		case WM_NOTIFY: {
			LPNMHDR pNmh = (LPNMHDR)lParam;
			if (pNmh->idFrom == ID_PROCESS_LISTVIEW && pNmh->code == NM_RCLICK) {
				HMENU hMenu = CreatePopupMenu();
				AppendMenu(hMenu, MF_STRING, MENU_REFRESH, "刷新(&R)");
				AppendMenu(hMenu, MF_SEPARATOR, 0, "");
				AppendMenu(hMenu, MF_STRING, MENU_PROCESS_TERMINATE, "结束(&T)");
				AppendMenu(hMenu, MF_STRING, MENU_PROCESS_FORCE_TERMINATE, "强制结束(&F)");
				AppendMenu(hMenu, MF_STRING, MENU_PROCESS_LOCK, "锁定(&L)");
				AppendMenu(hMenu, MF_STRING, MENU_PROCESS_SUSPEND, "挂起(&S)");
				AppendMenu(hMenu, MF_STRING, MENU_PROCESS_RESUME, "恢复(&E)");
				AppendMenu(hMenu, MF_SEPARATOR, 0, "");
				AppendMenu(hMenu, MF_STRING, MENU_THREAD_QUERY, "查看线程信息");
				AppendMenu(hMenu, MF_STRING, MENU_HANDLE_QUERY, "查看句柄信息");
				AppendMenu(hMenu, MF_STRING, MENU_WINDOW_QUERY, "查询窗口信息");
				AppendMenu(hMenu, MF_STRING, MENU_MODULE_QUERY, "查询模块信息");

				ShowMenu(hwnd, hMenu, lParam);
				break;
			}
		}
		case WM_COMMAND: {
			HWND hProcessListView = GetWnd(ID_PROCESS_LISTVIEW);
			int iSelectItem = SendMessage(hProcessListView, LVM_GETNEXTITEM, -1, LVNI_SELECTED);

			switch (LOWORD(wParam)) {
				case MENU_REFRESH: {
					QueryProcess(GetWnd(ID_PROCESS_LISTVIEW));
					break;
				}
				case MENU_PROCESS_TERMINATE: {
					if (iSelectItem == -1) break;
					if (MessageBox(hwnd, "你真的要结束它吗？结束系统进程可能导致系统不稳定!", "", MB_YESNO | MB_ICONWARNING) == IDYES) {
						ULONG64 dwPID = GetDwordByISelectItem(hProcessListView, iSelectItem, 1);
						if (!dwPID) break;

						if (dwPID == GetCurrentProcessId()) {
							PostQuitMessage(0);
							break;
						}

						//ULONG64 hProcess = 0;
						//DWORD dwReturn = 0;
						//if (!DeviceIoControl(hSys, CTL_CODE_OPEN_PROCESS, &dwPID, sizeof(ULONG64), &hProcess, sizeof(ULONG64), &dwReturn, NULL)){
						//	break;
						//}
						CHAR Buffer[MAX_PATH];
						HANDLE hProcess = OpenProcess(PROCESS_TERMINATE, FALSE, dwPID);
						if (!TerminateProcess((HANDLE)hProcess, 0)) {
							snprintf(Buffer, sizeof(Buffer), "结束进程失败! 错误码: %d", GetLastError());
							MessageBox(hwnd, Buffer, "进程", MB_OK | MB_ICONERROR);
							CloseHandle(hProcess);
							break;
						}
						CloseHandle(hProcess);
						MessageBox(hwnd, "结束进程成功", "进程", MB_OK | MB_ICONINFORMATION);
						//QueryProcess(hProcessListView);
						SendMessage(hProcessListView, LVM_DELETEITEM, iSelectItem, 0);
					}
					break;
				}
				case MENU_PROCESS_FORCE_TERMINATE: {
					if (iSelectItem == -1) break;
					if (MessageBox(hwnd, "你真的要结束它吗？结束系统进程可能导致系统不稳定!", "", MB_YESNO | MB_ICONWARNING) == IDYES) {
						ULONG64 dwPID = GetDwordByISelectItem(hProcessListView, iSelectItem, 1);
						if (!dwPID) break;

						if (dwPID == GetCurrentProcessId()) {
							PostQuitMessage(0);
							break;
						}

						DWORD dwReturn = 0;
						CHAR Buffer[MAX_PATH];
						if (!DeviceIoControl(hSys, CTL_CODE_TERMINATE_PROCESS, &dwPID, sizeof(ULONG64), NULL, 0, &dwReturn, NULL)) {
							snprintf(Buffer, sizeof(Buffer), "强制结束进程失败! 返回状态: %d", dwReturn);
							MessageBox(hwnd, Buffer, "进程", MB_OK | MB_ICONERROR);
							break;
						}
						MessageBox(hwnd, "强制结束进程成功", "进程", MB_OK | MB_ICONINFORMATION);
						//QueryProcess(hProcessListView);
						SendMessage(hProcessListView, LVM_DELETEITEM, iSelectItem, 0);
					}
					break;
				}
				case MENU_PROCESS_LOCK: {
					if (iSelectItem == -1) break;
					if (MessageBox(hwnd, "你真的要锁定它吗?", "", MB_YESNO) == IDYES) {
						ULONG64 dwPID = GetDwordByISelectItem(hProcessListView, iSelectItem, 1);
						if (!dwPID) break;

						DWORD dwReturn = 0;
						CHAR Buffer[MAX_PATH];
						if (!DeviceIoControl(hSys, CTL_CODE_PROTECT_PROCESS, &dwPID, sizeof(ULONG64), NULL, 0, &dwReturn, NULL)) {
							snprintf(Buffer, sizeof(Buffer), "锁定进程失败! 返回状态: %d", dwReturn);
							MessageBox(hwnd, Buffer, "进程", MB_OK | MB_ICONERROR);
							break;
						}
						MessageBox(hwnd, "锁定进程成功", "进程", MB_OK | MB_ICONINFORMATION);
						//QueryProcess(hProcessListView);
					}
					break;
				}
				case MENU_PROCESS_SUSPEND: {
					if (iSelectItem == -1) break;
					if (MessageBox(hwnd, "你真的要挂起它吗?挂起系统进程可能导致系统不稳定!", "", MB_YESNO | MB_ICONWARNING) == IDYES) {
						ULONG64 dwPID = GetDwordByISelectItem(hProcessListView, iSelectItem, 1);
						if (!dwPID) break;

						DWORD dwReturn;
						CHAR Buffer[MAX_PATH];
						if (!DeviceIoControl(hSys, CTL_CODE_SUSPEND_PROCESS, &dwPID, sizeof(ULONG64), NULL, 0, &dwReturn, NULL)) {
							snprintf(Buffer, sizeof(Buffer), "挂起进程失败! 返回状态: %d", dwReturn);
							MessageBox(hwnd, Buffer, "进程", MB_OK | MB_ICONERROR);
							break;
						}
						MessageBox(hwnd, "挂起进程成功", "进程", MB_OK | MB_ICONINFORMATION);
						QueryProcess(GetWnd(ID_PROCESS_LISTVIEW));
					}
					break;
				}
				case MENU_PROCESS_RESUME: {
					if (iSelectItem == -1) break;
					if (MessageBox(hwnd, "你真的要恢复它吗?恢复系统进程可能导致系统不稳定!", "", MB_YESNO | MB_ICONWARNING) == IDYES) {
						ULONG64 dwPID = GetDwordByISelectItem(hProcessListView, iSelectItem, 1);
						if (!dwPID) break;

						DWORD dwReturn;
						CHAR Buffer[MAX_PATH];
						if (!DeviceIoControl(hSys, CTL_CODE_RESUME_PROCESS, &dwPID, sizeof(ULONG64), NULL, 0, &dwReturn, NULL)) {
							snprintf(Buffer, sizeof(Buffer), "恢复进程失败! 返回状态: %d", dwReturn);
							MessageBox(hwnd, Buffer, "进程", MB_OK | MB_ICONERROR);
							break;
						}
						MessageBox(hwnd, "恢复进程成功", "进程", MB_OK | MB_ICONINFORMATION);
						QueryProcess(GetWnd(ID_PROCESS_LISTVIEW));
					}
					break;
				}
				case MENU_THREAD_QUERY: {
					ShowWindowWithLock(hMainWnd, hThreadWnd, "进程", "线程", hProcessListView, iSelectItem, 1);
					break;
				}
				case MENU_HANDLE_QUERY: {
					ShowWindowWithLock(hMainWnd, hHandleWnd, "进程", "句柄", hProcessListView, iSelectItem, 1);
					break;
				}
				case MENU_WINDOW_QUERY: {
					ShowWindowWithLock(hMainWnd, hWindowWnd, "进程", "窗口", hProcessListView, iSelectItem, 1);
					break;
				}
				case MENU_MODULE_QUERY: {
					ShowWindowWithLock(hMainWnd, hModuleWnd, "进程", "模块", hProcessListView, iSelectItem, 1);
					break;
				}
			}
			break;
		}
		default:
			return DefWindowProc(hwnd, Message, wParam, lParam);
			break;
	}
	return 0;
}

static LPCSTR threadState[10] = {"已初始化", "就绪", "运行", "即将运行", "终止", "等待", "状态切换", "延迟就绪", "等待门对象"};
BOOL QueryThreads(HWND hwndListView, ULONG64 pid) {
	ULONG64 size = sizeof(QUERY_THREAD_INFORMATION) + 1023 * sizeof(THREAD_INFO);
	PQUERY_THREAD_INFORMATION qTpin = (PQUERY_THREAD_INFORMATION)malloc(size);
	if (!qTpin) return FALSE;
	DWORD dwReturn;
	ULONG64 dwPid = pid;
	ShowWindow(hwndListView, SW_HIDE);
	SendMessage(hwndListView, LVM_DELETEALLITEMS, 0, 0);
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_THREADS, &dwPid, sizeof(ULONG64), qTpin, size, &dwReturn, NULL)) {
		free(qTpin);
		ShowWindow(hwndListView, SW_SHOW);
		return FALSE;
	}
	LVITEM lvi;
	CHAR Buffer[260];
	lvi.mask = LVIF_TEXT;
	lvi.iItem = 0;
	USHORT index = 0;
	lvi.pszText = Buffer;
	while (index < qTpin->numberOfThreads) {
		snprintf(Buffer, sizeof(Buffer), "%lu", qTpin->infos[index].threadId);
		lvi.iSubItem = 0;
		SendMessage(hwndListView, LVM_INSERTITEM, 0, (LPARAM)&lvi);
		snprintf(Buffer, sizeof(Buffer), "0x%016llX", qTpin->infos[index].ThreadEntry);

		lvi.iSubItem ++;
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);
		snprintf(Buffer, sizeof(Buffer), "%ld", qTpin->infos[index].basePriority);

		lvi.iSubItem ++;
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		//snprintf(Buffer, sizeof(Buffer), "%ld", qTpin->infos[index].State);
		lvi.iSubItem ++;
		if (qTpin->infos[index].State < 10) {
			lvi.pszText = (LPSTR)threadState[qTpin->infos[index].State];
		} else {
			lvi.pszText = (LPSTR)"未知状态";
		}
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		index++;
		lvi.iItem++;
	}
	free(qTpin);
	ShowWindow(hwndListView, SW_SHOW);
	return TRUE;
}

BOOL QueryHandles(HWND hwndListView, ULONG64 pid) {
	DWORD dwReturn;
	ULONG64 ObjectDataSize = sizeof(QUERY_OBJECT_TYPE_INFORMATION);
	PQUERY_OBJECT_TYPE_INFORMATION qOpin = (PQUERY_OBJECT_TYPE_INFORMATION)malloc(ObjectDataSize);
	if (!qOpin) return FALSE;
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_OBJECT_TYPE_DATA, NULL, 0, qOpin, ObjectDataSize, &dwReturn, NULL)) {
		free(qOpin);
		return FALSE;
	}
	
	ULONG64 size = sizeof(QUERY_HANDLE_INFORMATION) + 1023 * sizeof(HANDLE_INFORMATION);
	PQUERY_HANDLE_INFORMATION qHpin = (PQUERY_HANDLE_INFORMATION)malloc(size);
	if (!qHpin) return FALSE;
	ULONG64 dwPid = pid;
	ShowWindow(hwndListView, SW_HIDE);
	SendMessage(hwndListView, LVM_DELETEALLITEMS, 0, 0);
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_HANDLE, &dwPid, sizeof(ULONG64), qHpin, size, &dwReturn, NULL)) {
		free(qHpin);
		free(qOpin);
		ShowWindow(hwndListView, SW_SHOW);
		return FALSE;
	}
	LVITEM lvi;
	CHAR Buffer[260];
	lvi.mask = LVIF_TEXT;
	lvi.iItem = 0;
	USHORT index = 0;
	lvi.pszText = Buffer;
	
	LVITEMW lviw;
	WCHAR WideBuffer[50];
	lviw.mask = LVIF_TEXT;
	lviw.iItem = 0;
	lviw.iSubItem = 3;
	lviw.pszText = WideBuffer;
	while (index < qHpin->numberOfHandles) {
		//snprintf(Buffer, sizeof(Buffer), "% hu", qHpin->infos[index].HandleValue);
		snprintf(Buffer, sizeof(Buffer), "0x%08X", qHpin->infos[index].HandleValue);
		lvi.iSubItem = 0;
		SendMessage(hwndListView, LVM_INSERTITEM, 0, (LPARAM)&lvi);

		snprintf(Buffer, sizeof(Buffer), "0x%016llX", qHpin->infos[index].ObjectAddr);
		lvi.iSubItem ++;
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);

		snprintf(Buffer, sizeof(Buffer), "0x%08X", qHpin->infos[index].GrantedAccess);
		lvi.iSubItem ++;
		SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);
		
		//snprintf(Buffer, sizeof(Buffer), "%ld", qTpin->infos[index].State);
		lvi.iSubItem ++;
		//lvi.pszText = Buffer;
		/*if (qHpin->infos[index].objectType < 29){
			lvi.pszText = (LPSTR)handleTypes[qHpin->infos[index].objectType];
		} else {
			lvi.pszText = "未知类型";
		}*/
		UCHAR ObjectType = qHpin->infos[index].objectType;
		if (ObjectType < qOpin->numberOfObjectTypes && ObjectType >= 2){
			memcpy(WideBuffer, qOpin->infos[ObjectType-2].Name, 24 * sizeof(WCHAR));
			//MessageBoxW(NULL, WideBuffer, L"", MB_OK);
			SendMessage(hwndListView, LVM_SETITEMW, 0, (LPARAM)&lviw);
		} else {
			strcpy(Buffer, "未知类型");
			SendMessage(hwndListView, LVM_SETITEM, 0, (LPARAM)&lvi);
		}
		//snprintf(Buffer, sizeof(Buffer), "%ld", qHpin->infos[index].objectType);
		
		index++;
		lvi.iItem++;
		lviw.iItem++;
	}
	free(qHpin);
	free(qOpin);
	ShowWindow(hwndListView, SW_SHOW);
	return TRUE;
}

typedef struct _EnumWindowData {
	ULONG64 pid;
	HWND hwndListView;
	LVITEM lvi;
	CHAR Buffer[260];
} EnumWindowData, *PEnumWindowData;

BOOL CALLBACK WndEnumProc(HWND Currenthwnd, LPARAM lParam) {
	DWORD currentPID, currentTID;
	currentTID = GetWindowThreadProcessId(Currenthwnd, &currentPID);
	if (currentPID != ((PEnumWindowData)lParam)->pid) return TRUE;
	HWND hwnd = ((PEnumWindowData)lParam)->hwndListView;
	LPLVITEMA lvi = &((PEnumWindowData)lParam)->lvi;
	LPSTR Buffer = (LPSTR)((PEnumWindowData)lParam)->Buffer;

	lvi->iSubItem = 0;
	snprintf(Buffer, sizeof(Buffer), "%d", currentPID);
	SendMessage(hwnd, LVM_INSERTITEM, 0, (LPARAM)lvi);

	lvi->iSubItem ++;
	snprintf(Buffer, sizeof(Buffer), "%u", (ULONG64)Currenthwnd);
	SendMessage(hwnd, LVM_SETITEM, 0, (LPARAM)lvi);

	lvi->iSubItem ++;
	snprintf(Buffer, sizeof(Buffer), "%d", currentTID);
	SendMessage(hwnd, LVM_SETITEM, 0, (LPARAM)lvi);

	lvi->iSubItem ++;
	GetWindowText(Currenthwnd, Buffer, MAX_PATH);
	SendMessage(hwnd, LVM_SETITEM, 0, (LPARAM)lvi);

	lvi->iSubItem ++;
	GetClassName(Currenthwnd, Buffer, MAX_PATH);
	SendMessage(hwnd, LVM_SETITEM, 0, (LPARAM)lvi);

	lvi->iSubItem ++;
	snprintf(Buffer, sizeof(Buffer), "0x%08X", GetWindowLong(Currenthwnd, GWL_STYLE));
	SendMessage(hwnd, LVM_SETITEM, 0, (LPARAM)lvi);

	lvi->iSubItem ++;
	snprintf(Buffer, sizeof(Buffer), "0x%08X", GetWindowLong(Currenthwnd, GWL_EXSTYLE));
	SendMessage(hwnd, LVM_SETITEM, 0, (LPARAM)lvi);
	
	lvi->iSubItem ++;
	RECT rect;
	GetWindowRect(Currenthwnd, &rect);
	snprintf(Buffer, sizeof(Buffer), "%d x %d", rect.right - rect.left, rect.bottom - rect.top);
	SendMessage(hwnd, LVM_SETITEM, 0, (LPARAM)lvi);
	return TRUE;
}

BOOL QueryWindows(HWND hwndListview, ULONG64 pid) {
	EnumWindowData data;
	data.hwndListView = hwndListview;
	data.pid = pid;
	data.lvi.mask = LVIF_TEXT;
	data.lvi.iItem = 0;
	data.lvi.pszText = data.Buffer;
	ShowWindow(hwndListview, SW_HIDE);
	SendMessage(hwndListview, LVM_DELETEALLITEMS, 0, 0);
	EnumWindows(WndEnumProc, (LPARAM)&data);
	ShowWindow(hwndListview, SW_SHOW);
	return TRUE;
}
/*
BOOL ChildWndEnumProc(HWND hwnd, LPARAM lParam){
	HWND hwndListView = ((PEnumWindowData)lParam)->hwndListView;
	LPLVITEMA lvi = &((PEnumWindowData)lParam)->lvi;
	LPSTR Buffer = (LPSTR)((PEnumWindowData)lParam)->Buffer;

	lvi->iSubItem = 0;

}

BOOL QueryChildWindows(HWND hwndListView, HWND hwndTarget){
	EnumWindowData data;
	data.hwndListView = hwndListView;
	data.lvi.mask = LVIF_TEXT;
	data.lvi.iItem = 0;
	data.lvi.pszText = data.Buffer;
	SendMessage(hwndListView, LVM_DELETEALLITEMS, 0, 0);

}
*/
LRESULT CALLBACK windowWndProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam) {
	switch (Message) {
		case WM_NOTIFY: {
			LPNMHDR pNmh = (LPNMHDR)lParam;
			if (pNmh->idFrom = ID_HANDLE_LISTVIEW && pNmh->code == NM_RCLICK) {
				HMENU hMenu = CreatePopupMenu();
				AppendMenu(hMenu, MF_STRING, MENU_REFRESH, "刷新(&R)");
				AppendMenu(hMenu, MF_SEPARATOR, 0, "");
				//AppendMenu(hMenu, MF_STRING, MENU_WINDOW_INFORMATION, "详细信息(&I)");
				AppendMenu(hMenu, MF_STRING, MENU_WINDOW_QUERY_CHILDWINDOW, "遍历子窗口(&C)");
				AppendMenu(hMenu, MF_SEPARATOR, 0, "");
				AppendMenu(hMenu, MF_STRING, MENU_WNDCTL_CLOSE, "关闭窗口(&D)");
				AppendMenu(hMenu, MF_STRING, MENU_WNDCTL_HIDE, "隐藏窗口(&H)");
				AppendMenu(hMenu, MF_STRING, MENU_WNDCTL_SHOW, "显示窗口(&S)");
				AppendMenu(hMenu, MF_STRING, MENU_WNDCTL_FREEZE, "冻结窗口(&F)");
				AppendMenu(hMenu, MF_STRING, MENU_WNDCTL_ENABLE, "激活窗口(&E)");
				AppendMenu(hMenu, MF_STRING, MENU_WNDCTL_MAXIMIZE, "最大化窗口(&A)");
				AppendMenu(hMenu, MF_STRING, MENU_WNDCTL_MINIMIZE, "最小化窗口(&I)");
				AppendMenu(hMenu, MF_STRING, MENU_WNDCTL_SETFORE, "前置窗口(&G)");

				ShowMenu(hwnd, hMenu, lParam);
				break;
			}
			break;
		}
		case WM_COMMAND: {
			HWND hWindowListView = GetWnd(ID_WINDOW_LISTVIEW);
			int iSelectItem = SendMessage(hWindowListView, LVM_GETNEXTITEM, -1, LVNI_SELECTED);
			switch (LOWORD(wParam)) {
				case MENU_REFRESH: {
					QueryWindows(hWindowListView, dwCurrentPID);
					break;
				}
				/*case MENU_WINDOW_QUERY_INFORMATION: {
					ShowWindowWithLock(hwnd, hWindowInfoWnd, "窗口", "详细", GetDlgItem(hwnd, ID_WINDOW_LISTVIEW), iSelectItem, 0);
					QueryWindowData(hWindowInfoWnd);
					break;
				}*/
				case MENU_WINDOW_QUERY_CHILDWINDOW: {
					break;
				}
				default: {
					if (iSelectItem == -1) break;
					HWND hwndTarget = (HWND)GetDwordByISelectItem(hWindowListView, iSelectItem, 1);
					if (!hwndTarget) break;
					CHAR Buffer[MAX_PATH];
					switch (LOWORD(wParam)) {
						case MENU_WNDCTL_CLOSE: {
							if (MessageBox(hwnd, "你真的要关闭这个窗口吗？", "窗口", MB_YESNO | MB_ICONWARNING) == IDYES) {
								BOOL bOk = FALSE;
								bOk |= !SendMessage(hwndTarget, WM_CLOSE, 0, 0);
								bOk |= !SendMessage(hwndTarget, WM_DESTROY, 0, 0);
								bOk |= !SendMessage(hwndTarget, WM_NCDESTROY, 0, 0);
								bOk |= CloseWindow(hwndTarget);
								bOk |= DestroyWindow(hwndTarget);
								if (!bOk) {
									snprintf(Buffer, sizeof(Buffer), "关闭失败！错误码: %d", GetLastError());
									MessageBox(hwnd, Buffer, "窗口", MB_OK | MB_ICONERROR);
									break;
								}
								MessageBox(hwnd, "关闭成功", "窗口", MB_OK | MB_ICONINFORMATION);
								QueryWindows(hWindowListView, dwCurrentPID);
							}
							break;
						}
						case MENU_WNDCTL_HIDE: {
							if (MessageBox(hwnd, "你真的要隐藏这个窗口吗？", "窗口", MB_YESNO | MB_ICONWARNING) == IDYES) {
								if (!ShowWindow(hwndTarget, SW_HIDE)) {
									snprintf(Buffer, sizeof(Buffer), "隐藏失败！错误码: %d", GetLastError());
									MessageBox(hwnd, Buffer, "窗口", MB_OK | MB_ICONERROR);
									break;
								}
								MessageBox(hwnd, "隐藏成功", "窗口", MB_OK | MB_ICONINFORMATION);
								QueryWindows(hWindowListView, dwCurrentPID);
							}
							break;
						}
						case MENU_WNDCTL_SHOW: {
							if (MessageBox(hwnd, "你真的要显示这个窗口吗？", "窗口", MB_YESNO | MB_ICONWARNING) == IDYES) {
								if (ShowWindow(hwndTarget, SW_SHOW)) {
									snprintf(Buffer, sizeof(Buffer), "显示失败！错误码: %d", GetLastError());
									MessageBox(hwnd, Buffer, "窗口", MB_OK | MB_ICONERROR);
									break;
								}
								MessageBox(hwnd, "显示成功", "窗口", MB_OK | MB_ICONINFORMATION);
								QueryWindows(hWindowListView, dwCurrentPID);
							}
							break;
						}
						case MENU_WNDCTL_FREEZE: {
							if (MessageBox(hwnd, "你真的要冻结这个窗口吗？", "窗口", MB_YESNO | MB_ICONWARNING) == IDYES) {
								if (!EnableWindow(hwndTarget, FALSE)) {
									snprintf(Buffer, sizeof(Buffer), "冻结失败！错误码: %d", GetLastError());
									MessageBox(hwnd, Buffer, "窗口", MB_OK | MB_ICONERROR);
									break;
								}
								MessageBox(hwnd, "冻结成功", "窗口", MB_OK | MB_ICONINFORMATION);
								QueryWindows(hWindowListView, dwCurrentPID);
							}
							break;
						}
						case MENU_WNDCTL_ENABLE: {
							if (MessageBox(hwnd, "你真的要激活这个窗口吗？", "窗口", MB_YESNO | MB_ICONWARNING) == IDYES) {
								if (!EnableWindow(hwndTarget, TRUE)) {
									snprintf(Buffer, sizeof(Buffer), "激活失败！错误码: %d", GetLastError());
									MessageBox(hwnd, Buffer, "窗口", MB_OK | MB_ICONERROR);
									break;
								}
								MessageBox(hwnd, "激活成功", "窗口", MB_OK | MB_ICONINFORMATION);
								QueryWindows(hWindowListView, dwCurrentPID);
							}
							break;
						}
						case MENU_WNDCTL_MAXIMIZE: {
							if (MessageBox(hwnd, "你真的要最大化这个窗口吗？", "窗口", MB_YESNO | MB_ICONWARNING) == IDYES) {
								if (!ShowWindow(hwndTarget, SW_MAXIMIZE)) {
									snprintf(Buffer, sizeof(Buffer), "最大化失败！错误码: %d", GetLastError());
									MessageBox(hwnd, Buffer, "窗口", MB_OK | MB_ICONERROR);
									break;
								}
								MessageBox(hwnd, "最大化成功", "窗口", MB_OK | MB_ICONINFORMATION);
								QueryWindows(hWindowListView, dwCurrentPID);
							}
							break;
						}
						case MENU_WNDCTL_MINIMIZE: {
							if (MessageBox(hwnd, "你真的要最小化这个窗口吗？", "窗口", MB_YESNO | MB_ICONWARNING) == IDYES) {
								if (!ShowWindow(hwndTarget, SW_MINIMIZE)) {
									snprintf(Buffer, sizeof(Buffer), "最小化失败！错误码: %d", GetLastError());
									MessageBox(hwnd, Buffer, "窗口", MB_OK | MB_ICONERROR);
									break;
								}
								MessageBox(hwnd, "最小化成功", "窗口", MB_OK | MB_ICONINFORMATION);
								QueryWindows(hWindowListView, dwCurrentPID);
							}
							break;
						}
						case MENU_WNDCTL_SETFORE: {
							if (MessageBox(hwnd, "你真的要前置这个窗口吗？", "窗口", MB_YESNO | MB_ICONWARNING) == IDYES) {
								if (!SetForegroundWindow(hwndTarget)) {
									snprintf(Buffer, sizeof(Buffer), "前置失败！错误码: %d", GetLastError());
									MessageBox(hwnd, Buffer, "窗口", MB_OK | MB_ICONERROR);
									break;
								}
								MessageBox(hwnd, "前置成功", "窗口", MB_OK | MB_ICONINFORMATION);
								QueryWindows(hWindowListView, dwCurrentPID);
							}
							break;
						}
					}
					break;
				}
			}
			break;
		}
		case UM_INITTHREADS: {
			dwCurrentPID = lParam;
			QueryWindows(GetWnd(ID_WINDOW_LISTVIEW), dwCurrentPID);
			break;
		}
		case WM_CLOSE: {
			EnableWindow(hMainWnd, TRUE);
			ShowWindow(hwnd, SW_HIDE);
			break;
		}
		default:
			return DefWindowProc(hwnd, Message, wParam, lParam);
			break;
	}
	return 0;
}

LRESULT CALLBACK handleWndProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam) {
	switch (Message) {
		case UM_INITTHREADS: {
			dwCurrentPID = lParam;
			QueryHandles(GetWnd(ID_HANDLE_LISTVIEW), dwCurrentPID);
			break;
		}
		case WM_NOTIFY: {
			LPNMHDR pNmh = (LPNMHDR)lParam;
			if (pNmh->idFrom = ID_HANDLE_LISTVIEW && pNmh->code == NM_RCLICK) {
				HMENU hMenu = CreatePopupMenu();
				AppendMenu(hMenu, MF_STRING, MENU_REFRESH, "刷新(&R)");
				AppendMenu(hMenu, MF_SEPARATOR, 0, "");
				AppendMenu(hMenu, MF_STRING, MENU_HANDLE_CLOSE, "关闭");
				ShowMenu(hwnd, hMenu, lParam);
				break;
			}
			break;
		}
		case WM_COMMAND: {
			HWND hHandleListView = GetWnd(ID_HANDLE_LISTVIEW);
			int iSelectItem = SendMessage(hHandleListView, LVM_GETNEXTITEM, -1, LVNI_SELECTED);

			switch (LOWORD(wParam)) {
				case MENU_REFRESH: {
					QueryHandles(hHandleListView, dwCurrentPID);
					break;
				}
				case MENU_HANDLE_CLOSE: {
					ULONG64 Parameters[2];
					Parameters[0] = dwCurrentPID;
					Parameters[1] = Get64ByScannerISelectItem(hHandleListView, iSelectItem, 0, "0x%X");
					DWORD dwReturn;
					if (!DeviceIoControl(hSys, CTL_CODE_CLOSE_HANDLE, (PVOID)Parameters, sizeof(Parameters), NULL, 0, &dwReturn, NULL)){
						break;
					}
					QueryHandles(hHandleListView, dwCurrentPID);
					break;
				}
			}
			break;
		}
		case WM_CLOSE: {
			EnableWindow(hMainWnd, TRUE);
			ShowWindow(hwnd, SW_HIDE);
			break;
		}
		default:
			return DefWindowProc(hwnd, Message, wParam, lParam);
			break;
	}
	return 0;
}

LRESULT CALLBACK threadWndProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam) {
	switch (Message) {
		case UM_INITTHREADS: {
			dwCurrentPID = lParam;
			QueryThreads(GetWnd(ID_THREAD_LISTVIEW), dwCurrentPID);
			break;
		}
		case WM_NOTIFY: {
			LPNMHDR pNmh = (LPNMHDR)lParam;
			if (pNmh->idFrom == ID_THREAD_LISTVIEW && pNmh->code == NM_RCLICK) {
				HMENU hMenu = CreatePopupMenu();
				AppendMenu(hMenu, MF_STRING, MENU_REFRESH, "刷新(&R)");
				AppendMenu(hMenu, MF_SEPARATOR, 0, "");
				AppendMenu(hMenu, MF_STRING, MENU_THREAD_TERMINATE, "结束(&T)");
				AppendMenu(hMenu, MF_STRING, MENU_THREAD_FORCE_TERMINATE, "强制结束(&F)");
				AppendMenu(hMenu, MF_STRING, MENU_THREAD_SUSPEND, "挂起(&S)");
				AppendMenu(hMenu, MF_STRING, MENU_THREAD_RESUME, "恢复(&E)");

				ShowMenu(hwnd, hMenu, lParam);
				break;
			}
			break;
		}
		case WM_COMMAND: {
			HWND hThreadListView = GetWnd(ID_THREAD_LISTVIEW);
			int iSelectItem = SendMessage(hThreadListView, LVM_GETNEXTITEM, -1, LVNI_SELECTED);

			switch (LOWORD(wParam)) {
				case MENU_REFRESH: {
					QueryThreads(GetWnd(ID_THREAD_LISTVIEW), dwCurrentPID);
					break;
				}
				case MENU_THREAD_TERMINATE: {
					if (iSelectItem == -1) break;
					ULONG64 dwTID = GetDwordByISelectItem(hThreadListView, iSelectItem, 0);
					if (!dwTID) break;

					if (dwTID == GetCurrentThreadId()) {
						PostQuitMessage(0);
						break;
					}

					if (MessageBox(NULL, "你真的要结束它吗?结束系统线程可能导致系统不稳定", "", MB_YESNO | MB_ICONWARNING) == IDYES) {
						HANDLE hThread = OpenThread(THREAD_TERMINATE, FALSE, dwTID);
						CHAR Buffer[MAX_PATH];
						if (!TerminateThread(hThread, 0)) {
							snprintf(Buffer, sizeof(Buffer), "结束线程失败! 错误码: %d", GetLastError());
							MessageBox(hwnd, Buffer, "线程", MB_OK | MB_ICONERROR);
							CloseHandle(hThread);
							break;
						}
						CloseHandle(hThread);
						MessageBox(hwnd, "结束线程成功", "线程", MB_OK | MB_ICONINFORMATION);
						QueryThreads(hThreadListView, dwCurrentPID);
					}
					break;
				}
				case MENU_THREAD_FORCE_TERMINATE: {
					if (iSelectItem == -1) break;
					ULONG64 dwTID = GetDwordByISelectItem(hThreadListView, iSelectItem, 0);
					if (!dwTID) break;

					if (dwTID == GetCurrentThreadId()) {
						PostQuitMessage(0);
						break;
					}

					if (MessageBox(hwnd, "你真的要结束它吗？这可能导致系统不稳定!", "", MB_YESNO | MB_ICONWARNING) == IDYES) {
						DWORD dwReturn;
						CHAR Buffer[MAX_PATH];
						if (!DeviceIoControl(hSys, CTL_CODE_TERMINATE_THREAD, &dwTID, sizeof(ULONG64), NULL, 0, &dwReturn, NULL)) {
							snprintf(Buffer, sizeof(Buffer), "强制结束线程失败! 返回状态: %d", dwReturn);
							MessageBox(hwnd, Buffer, "线程", MB_OK | MB_ICONERROR);
							break;
						}
						MessageBox(hwnd, "强制结束线程成功", "线程", MB_OK | MB_ICONINFORMATION);
						QueryThreads(hThreadListView, dwCurrentPID);
					}
					break;
				}
				case MENU_THREAD_SUSPEND: {
					if (iSelectItem == -1) break;
					if (MessageBox(hwnd, "你真的要挂起它吗？挂起系统线程可能导致系统不稳定", "", MB_YESNO | MB_ICONWARNING) == IDYES) {
						ULONG64 dwTID = GetDwordByISelectItem(hThreadListView, iSelectItem, 0);
						if (!dwTID) break;

						CHAR Buffer[MAX_PATH];

						HANDLE hThread = OpenThread(THREAD_ALL_ACCESS, FALSE, dwTID);
						if (!hThread) {
							snprintf(Buffer, sizeof(Buffer), "挂起线程失败1! 错误码: %d", GetLastError());
							MessageBox(hwnd, Buffer, "线程", MB_OK | MB_ICONERROR);
							break;
						}

						if (!SuspendThread(hThread)) {
							snprintf(Buffer, sizeof(Buffer), "挂起线程失败2! 错误码: %d", GetLastError());
							MessageBox(hwnd, Buffer, "线程", MB_OK | MB_ICONERROR);
							CloseHandle(hThread);
							break;
						}
						CloseHandle(hThread);
						MessageBox(hwnd, "挂起线程成功", "线程", MB_OK | MB_ICONINFORMATION);
						QueryThreads(hThreadListView, dwCurrentPID);
					}
					break;
				}
				case MENU_THREAD_RESUME: {
					if (iSelectItem == -1) break;
					if (MessageBox(hwnd, "你真的要恢复它吗？恢复系统线程可能导致系统不稳定", "", MB_YESNO | MB_ICONWARNING) == IDYES) {
						ULONG64 dwTID = GetDwordByISelectItem(hThreadListView, iSelectItem, 0);
						if (!dwTID) break;

						CHAR Buffer[MAX_PATH];

						HANDLE hThread = OpenThread(THREAD_ALL_ACCESS, FALSE, dwTID);
						if (!hThread) {
							snprintf(Buffer, sizeof(Buffer), "恢复线程失败1! 错误码: %d", GetLastError());
							MessageBox(hwnd, Buffer, "线程", MB_OK | MB_ICONERROR);
							break;
						}

						if (!ResumeThread(hThread)) {
							snprintf(Buffer, sizeof(Buffer), "恢复线程失败2! 错误码: %d", GetLastError());
							CloseHandle(hThread);
							MessageBox(hwnd, Buffer, "线程", MB_OK | MB_ICONERROR);
							break;
						}
						CloseHandle(hThread);
						MessageBox(hwnd, "恢复线程成功", "线程", MB_OK | MB_ICONINFORMATION);
						QueryThreads(hThreadListView, dwCurrentPID);
					}
					break;
				}
			}
			break;
		}
		case WM_CLOSE: {
			EnableWindow(hMainWnd, TRUE);
			//SetForegroundWindow(hMainWnd);
			ShowWindow(hwnd, SW_HIDE);
			break;
		}
		default:
			return DefWindowProc(hwnd, Message, wParam, lParam);
	}
	return 0;
}

LRESULT CALLBACK moduleWndProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam) {
	switch (Message) {
		case WM_NOTIFY: {
			LPNMHDR pNmh = (LPNMHDR)lParam;
			if (pNmh->idFrom == ID_MODULE_LISTVIEW && pNmh->code == NM_RCLICK) {
				HMENU hMenu = CreatePopupMenu();
				AppendMenu(hMenu, MF_STRING, MENU_REFRESH, "刷新(&R)");
				AppendMenu(hMenu, MF_SEPARATOR, 0, "");
				AppendMenu(hMenu, MF_STRING, MENU_MODULE_UNLOAD, "卸载(&U)");
				AppendMenu(hMenu, MF_STRING, MENU_MODULE_GLOBAL_UNLOAD, "全局卸载(&G)");
				AppendMenu(hMenu, MF_STRING, MENU_MODULE_DELETE_FILE, "删除模块文件(&F)");
				AppendMenu(hMenu, MF_SEPARATOR, 0, "");
				AppendMenu(hMenu, MF_STRING, MENU_MODULE_SHOW_DEPENT, "查看全局依赖关系(&D)");

				ShowMenu(hwnd, hMenu, lParam);
				break;
			}
			break;
		}
		case WM_COMMAND: {
			HWND hModuleListView = GetWnd(ID_MODULE_LISTVIEW);
			int iSelectItem = SendMessage(hModuleListView, LVM_GETNEXTITEM, -1, LVNI_SELECTED);
			switch (LOWORD(wParam)) {
				case MENU_REFRESH: {
					break;
				}
				case MENU_MODULE_UNLOAD: {
					if (iSelectItem == -1) break;
					break;
				}
				case MENU_MODULE_GLOBAL_UNLOAD: {
					if (iSelectItem == -1) break;
					break;
				}
				case MENU_MODULE_DELETE_FILE: {
					if (iSelectItem == -1) break;
					break;
				}
				case MENU_MODULE_SHOW_DEPENT: {
					if (iSelectItem == -1) break;
					break;
				}
			}
			break;
		}
		case WM_CLOSE: {
			EnableWindow(hMainWnd, TRUE);
			ShowWindow(hModuleWnd, SW_HIDE);
			break;
		}
		default:
			return DefWindowProc(hwnd, Message, wParam, lParam);
			break;
	}
	return 0;
}

void ReleaseReg(HKEY hKey) {
	RegDeleteValueW(hKey, L"ImagePath");
	RegDeleteValueW(hKey, L"Type");
	RegDeleteValueW(hKey, L"Start");
	RegDeleteValueW(hKey, L"ErrorControl");
	RegDeleteValueW(hKey, L"");
	HKEY hEnum;
	RegOpenKeyW(hKey, L"Enum", &hEnum);
	RegDeleteValueW(hEnum, L"0");
	RegDeleteValueW(hEnum, L"Count");
	RegDeleteValueW(hEnum, L"NextInstance");
	RegDeleteValueW(hEnum, L"");
	RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\services\\KTJLL\\Enum");
	RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\services\\KTJLL");
	RegCloseKey(hKey);
	RegCloseKey(hEnum);
}

HKEY InitReg(LPSTR Path) {
	HKEY hKey;
	DWORD disposition;
	LONG result = RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\services\\KTJLL", 0, NULL, \
	                              REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &hKey, &disposition);
	if (result != ERROR_SUCCESS) {
		return 0;
	}

	DWORD dwValue;
	result |= RegSetValueExA(hKey, "ImagePath", 0, REG_EXPAND_SZ, (const LPBYTE)Path, (strnlen(Path, MAX_PATH-1) + 1) * sizeof(CHAR));
	dwValue = SERVICE_KERNEL_DRIVER;
	result |= RegSetValueExW(hKey, L"Type", 0, REG_DWORD, (const LPBYTE)&dwValue, sizeof(DWORD));
	dwValue = SERVICE_DEMAND_START;
	result |= RegSetValueExW(hKey, L"Start", 0, REG_DWORD, (const LPBYTE)&dwValue, sizeof(DWORD));
	dwValue = SERVICE_ERROR_IGNORE;
	result |= RegSetValueExW(hKey, L"ErrorControl", 0, REG_DWORD, (const LPBYTE)&dwValue, sizeof(DWORD));
	if (result != ERROR_SUCCESS) {
		ReleaseReg(hKey);
		return NULL;
	}

	return hKey;
}

static TAB_INFO g_MainTabNames[]  = {
	{"进程", ID_PAGE_PROCESS, (LONG_PTR)WndPageProcessProc}, 
	{"内核钩子", ID_PAGE_KERNELHOOK, (LONG_PTR)WndPageKernelHookProc}
};

static TAB_INFO g_KHookTabNames[] = {
	{"SSDT", ID_PAGE_SSDT, (LONG_PTR)WndPageSSDTProc}, 
	{"SSSDT", ID_PAGE_SSSDT, (LONG_PTR)WndPageSSSDTProc}, 
	{"Object Hook", ID_PAGE_OBJHOOK, (LONG_PTR)WndPageObjectHook}
};

static COLUMN_INFO g_ProcessColumns[] = {
    {"映像名称", 150}, {"PID", 50}, {"父进程PID", 70}, {"映像路径", 200}, {"EPROCESS", 140}
};
static COLUMN_INFO g_HookColumns[] = {
    {"序号", 40}, {"函数名", 170}, {"原始函数地址", 140}, {"钩子状态", 60}, {"当前函数地址", 140}
};
static COLUMN_INFO g_ObjHookColumns[] = {
    {"函数名", 170}, {"原始函数地址", 140}, {"钩子状态", 60}, {"当前函数地址", 140}, {"Object类型", 80}
};
static COLUMN_INFO g_ThreadColumns[] = {
    {"TID", 100}, {"线程入口", 140}, {"优先级", 50}, {"状态", 75}
};
static COLUMN_INFO g_HandleColumns[] = {
    {"句柄值", 100}, {"对象地址", 140}, {"访问权限", 100}, {"句柄类型", 100}
};
static COLUMN_INFO g_WindowColumns[] = {
    {"PID", 50}, {"HWND", 60}, {"TID", 50}, {"窗口标题", 110},
    {"窗口类名", 120}, {"窗口样式", 90}, {"拓展样式", 90}, {"宽 x 高", 130},
};
static COLUMN_INFO g_ModuleColumns[] = {
    {"模块路径", 150}, {"基址", 140}, {"大小", 140},
};

TC_INFO tabControlInfo[] = {
    { ID_TAB_CONTROL_MAIN,       ID_MAIN_WND,  	    0, 0, 640, 25, 2, g_MainTabNames, 0, 24, 640, 433},
    { ID_TAB_CONTROL_KERNELHOOK, ID_PAGE_KERNELHOOK,0, 0, 640, 25, 3, g_KHookTabNames,0, 24, 640, 401},
};

LV_INFO listViewInfo[] = {
    { ID_PROCESS_LISTVIEW,	ID_PAGE_PROCESS,	2, 2, 626, 401, 5, g_ProcessColumns},
    { ID_SSDT_LISTVIEW,		ID_PAGE_SSDT,		2, 2, 626, 376, 5, g_HookColumns   },
    { ID_SSSDT_LISTVIEW,	ID_PAGE_SSSDT, 		2, 2, 626, 376, 5, g_HookColumns   },
    { ID_OBJHOOK_LISTVIEW,	ID_PAGE_OBJHOOK, 	2, 2, 626, 376, 5, g_ObjHookColumns},
    { ID_THREAD_LISTVIEW,	ID_THREAD_WND,		0, 0, 395, 475, 4, g_ThreadColumns },
    { ID_HANDLE_LISTVIEW,   ID_HANDLE_WND,		0, 0, 495, 272, 4, g_HandleColumns },
    { ID_WINDOW_LISTVIEW,   ID_WINDOW_WND,		0, 0, 695, 372, 8, g_WindowColumns },
    { ID_MODULE_LISTVIEW,   ID_MODULE_WND,		0, 0, 495, 475, 3, g_ModuleColumns },
};

bool InitWindow(PMSG msg, HINSTANCE hInstance, time_t startTime, time_t eachTime){
	WNDCLASS mainWndClass, threadWndClass, handleWndClass, windowWndClass, moduleWndClass;
	HWND mainHwnd;

	ZeroMemory(&mainWndClass, sizeof(WNDCLASS));

	mainWndClass.lpfnWndProc = mainWndProc;
	mainWndClass.hInstance = hInstance;
	mainWndClass.hbrBackground = (HBRUSH)(COLOR_WINDOW + 0);
	mainWndClass.lpszClassName = "Main";

	memcpy(&threadWndClass, &mainWndClass, sizeof(WNDCLASS));
	threadWndClass.lpfnWndProc = threadWndProc;
	threadWndClass.lpszClassName = "Thread";
	memcpy(&handleWndClass, &mainWndClass, sizeof(WNDCLASS));
	handleWndClass.lpfnWndProc = handleWndProc;
	handleWndClass.lpszClassName = "Handle";
	memcpy(&windowWndClass, &mainWndClass, sizeof(WNDCLASS));
	windowWndClass.lpfnWndProc = windowWndProc;
	windowWndClass.lpszClassName = "Window";
	memcpy(&moduleWndClass, &mainWndClass, sizeof(WNDCLASS));
	moduleWndClass.lpfnWndProc = moduleWndProc;
	moduleWndClass.lpszClassName = "Module";

	if (!RegisterClass(&mainWndClass) || !RegisterClass(&threadWndClass) || !RegisterClass(&handleWndClass) \
	        || !RegisterClass(&windowWndClass) || !RegisterClass(&moduleWndClass)) {
		printf("[ FATAL ] Cannot register window. Use %.0f ms\n", difftime(clock(), eachTime));
		return false;
	}

	mainHwnd = CreateWindowEx(WS_EX_CLIENTEDGE, "Main", "", WS_VISIBLE | WS_OVERLAPPED | WS_SYSMENU | WS_MINIMIZEBOX | WS_BORDER, \
	                          CW_USEDEFAULT, CW_USEDEFAULT, 640, 480, NULL, NULL, hInstance, NULL);

	if (mainHwnd == NULL) {
		printf("[ FATAL ] Cannot create window. Use %.0f ms\n", difftime(clock(), eachTime));
		return false;
	}
	hMainWnd = mainHwnd;
	SetWnd(ID_MAIN_WND, hMainWnd);

	hInfoTextWnd = CreateWindowEx(WS_EX_CLIENTEDGE, WC_EDIT, "", WS_CHILD | WS_VISIBLE | ES_READONLY, 2, 427, 626, 20, mainHwnd, \
	                              (HMENU)ID_INFO_TEXT, hInstance, NULL);
	SendMessage(hInfoTextWnd, WM_SETFONT, (WPARAM)Font, TRUE);

	hThreadWnd = CreateWindowEx(0, "Thread", "", WS_POPUPWINDOW | WS_CAPTION | WS_MINIMIZEBOX, \
			                   	300, 300, 400, 300, hMainWnd, NULL, hInstance, NULL);
	hHandleWnd = CreateWindowEx(0, "Handle", "", WS_POPUPWINDOW | WS_CAPTION | WS_MINIMIZEBOX, \
			                   	300, 300, 500, 300, hMainWnd, NULL, hInstance, NULL);
	hWindowWnd = CreateWindowEx(0, "Window", "", WS_POPUPWINDOW | WS_CAPTION | WS_MINIMIZEBOX, \
			                  	300, 300, 700, 400, hMainWnd, NULL, hInstance, NULL);
	hModuleWnd = CreateWindowEx(0, "Module", "", WS_POPUPWINDOW | WS_CAPTION | WS_MINIMIZEBOX, \
	                            400, 400, 500, 300, hMainWnd, NULL, hInstance, NULL);


	SetWnd(ID_THREAD_WND, hThreadWnd);
	SetWnd(ID_HANDLE_WND, hHandleWnd);
	SetWnd(ID_WINDOW_WND, hWindowWnd);
	SetWnd(ID_MODULE_WND, hModuleWnd);

	for (int i=0;i<sizeof(tabControlInfo)/sizeof(TC_INFO); i++){
		TC_INFO *tc = &tabControlInfo[i];

		HWND hParent = GetWnd(tc->ParentId);
		if (!hParent) continue;

		HWND hTab = CreateWindowEx(0, WC_TABCONTROL, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TCS_MULTISELECT,
									tc->x, tc->y, tc->width, tc->height, hParent, \
									(HMENU)(INT_PTR)tc->Id, hInstance, NULL);
		SendMessage(hTab, WM_SETFONT, (WPARAM)Font, TRUE);

		SetWnd(tc->Id, hTab);

		TCITEM tie = { 0 };
		tie.mask = TCIF_TEXT | TCIF_PARAM;
		for (int j=0;j<tc->TabCount;j++){
			TAB_INFO* ti = &tc->Tabs[j];

			tie.pszText = (LPSTR)ti->Name;

			HWND hPage = CreateWindowEx(0, WC_STATIC, "", WS_CHILD | WS_CLIPSIBLINGS,
										tc->cx, tc->cy, tc->cwidth, tc->cheight, hParent, \
										(HMENU)(INT_PTR)ti->Id, hInstance, NULL);
			SetWindowLongPtr(hPage, GWLP_WNDPROC, ti->WndProc);

			tie.lParam = (LPARAM)hPage;
			TabCtrl_InsertItem(hTab, j, &tie);

			SetWnd(ti->Id, hPage);
		}

		TabCtrl_SetCurSel(hTab, 0);
	}

	HWND hTcMain = GetWnd(ID_TAB_CONTROL_MAIN);
	ShowTabPage(hTcMain, 0);

	HWND hTcKerHook = GetWnd(ID_TAB_CONTROL_KERNELHOOK);
	ShowTabPage(hTcKerHook, 0);

	for (int i=0;i<sizeof(listViewInfo)/sizeof(LV_INFO); i++){
		LV_INFO *lv = &listViewInfo[i];

		HWND hParent = GetWnd(lv->ParentId);
		if (!hParent) continue;

		HWND hLv = CreateWindowEx(0, WC_LISTVIEW, NULL, WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS,
									lv->x, lv->y, lv->width, lv->height, hParent, \
									(HMENU)(INT_PTR)lv->Id, hInstance, NULL);
		ListView_SetExtendedListViewStyle(hLv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
		SendMessage(hLv, WM_SETFONT, (WPARAM)Font, TRUE);

		SetWnd(lv->Id, hLv);

		LVCOLUMN lvc;
		lvc.mask = LVCF_FMT | LVCF_WIDTH | LVCF_TEXT | LVCF_SUBITEM;
		lvc.fmt = LVCFMT_LEFT;
		lvc.iSubItem = 0;
		for (int j=0;j<lv->columnCount;j++){
			COLUMN_INFO* ci = &lv->Columns[j];

            lvc.iSubItem = j;
            lvc.pszText = (LPSTR)ci->Name;
            lvc.cx = ci->Width;
            ListView_InsertColumn(hLv, j, &lvc);
		}
	}

	QueryProcess(GetWnd(ID_PROCESS_LISTVIEW));

	return true;
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
	//puts("Main program start!");
	
	time_t startTime = clock(), eachTime = clock();

	HMODULE hNtdll = GetModuleHandle("ntdll.dll");

	_NtLoadDriver NtLoadDriver = (_NtLoadDriver)GetProcAddress(hNtdll, "NtLoadDriver");
	_NtUnLoadDriver NtUnloadDriver = (_NtUnLoadDriver)GetProcAddress(hNtdll, "NtUnloadDriver");
	_RtlAdjustPrivilege RtlAdjustPrivilege = (_RtlAdjustPrivilege)GetProcAddress(hNtdll, "RtlAdjustPrivilege");

	if (!NtLoadDriver || !NtUnloadDriver || !RtlAdjustPrivilege) {
		printf("[ FATAL ] Cannot load function. Error: %d. Use %.0f ms\n", GetLastError(), difftime(clock(), eachTime));
		//sprintf(errorBuffer, "动态加载失败! 错误码: %d", GetLastError());
		//MessageBox(NULL, errorBuffer, "", MB_OK | MB_ICONERROR);
		return 0;
	}
	
	printf("[ INIT ] Load function done. Use %.0f ms\n", difftime(clock(), eachTime));
	eachTime = clock();

	NTSTATUS status;
	
	BOOL bEnabled;
	status = RtlAdjustPrivilege(SeLoadDriverPrivilege, TRUE, FALSE, &bEnabled);
	if (!NT_SUCCESS(status)){
		printf("[ FATAL ] Cannot adjust privilege. Error: %d. Use %.0f ms\n", GetLastError(), difftime(clock(), eachTime));
		//sprintf(errorBuffer, "提权失败! 错误码: 0x%08X", status);
		//MessageBox(NULL, errorBuffer, "", MB_OK | MB_ICONERROR);
		return 0;
	}
	
	printf("[ INIT ] Adjust privilege done. Use %.0f ms\n", difftime(clock(), eachTime));
	eachTime = clock();

	CHAR Path[MAX_PATH];
	WCHAR TempPath[MAX_PATH];
	ZeroMemory(TempPath, sizeof(TempPath));
	ZeroMemory(Path, sizeof(Path));
	GetCurrentDirectoryW(MAX_PATH, TempPath);
	//wsprintfW(Path, L"\\??\\%ws\\KTJLL.sys", TempPath);
	snprintf(Path, sizeof(Path), "\\??\\%ws\\KTJLL.sys", TempPath);

	HANDLE hFile = CreateFileA(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE) {
		printf("[ FATAL ] Cannot create file. Error: %d. Use %.0f ms\n", GetLastError(), difftime(clock(), eachTime));
		//sprintf(errorBuffer, "无法写入文件,请清理目录! 错误码: %d", GetLastError());
		//MessageBox(NULL, errorBuffer, "", MB_OK | MB_ICONERROR);
	}

	DWORD bytesWritten;
	SetFilePointer(hFile, 0, NULL, FILE_END);
	SetEndOfFile(hFile);

	HRSRC hResInfo = FindResource(NULL, MAKEINTRESOURCE(2000), RT_RCDATA);
	if (!hResInfo){
		printf("[ FATAL ] Cannot find resource. Error: %d. Use %.0f ms\n", GetLastError(), difftime(clock(), eachTime));
	}

	HGLOBAL hResData = LoadResource(NULL, hResInfo);
	if (!hResData){
		printf("[ FATAL ] Cannot load resource. Error: %d. Use %.0f ms\n", GetLastError(), difftime(clock(), eachTime));
	}

	DWORD dwDataSize = SizeofResource(NULL, hResInfo);
	LPVOID pData = LockResource(hResData);

	if (!dwDataSize || dwDataSize == 0){
		printf("[ FATAL ] Resource error. Error: %d. Use %.0f ms\n", GetLastError(), difftime(clock(), eachTime));
	}

	WriteFile(hFile, pData, dwDataSize, &bytesWritten, NULL);
	CloseHandle(hFile);
	
	printf("[ INIT ] Write file done. Use %.0f ms\n", difftime(clock(), eachTime));
	eachTime = clock();

	HKEY hKey = InitReg(Path);
	UNICODE_STRING RegPath;
	RegPath.Buffer = (PWSTR)L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\KTJLL";
	RegPath.Length = wcslen(RegPath.Buffer) * sizeof(WCHAR);
	RegPath.MaximumLength = RegPath.Length;

	NtUnloadDriver(&RegPath);
	status = NtLoadDriver(&RegPath);
	DeleteFileA(Path);
	ReleaseReg(hKey);
	if (!NT_SUCCESS(status)) {
		printf("[ ERROR ] Cannot load driver. Error: %d. Use %.0f ms\n", GetLastError(), difftime(clock(), eachTime));
		//sprintf(errorBuffer, "加载驱动失败 请重试! 错误码: 0x%08X", status);
		//MessageBox(NULL, errorBuffer, "", MB_OK | MB_ICONERROR);
		//return 0;
	} else {
		printf("[ INIT ] Load driver done. Error: %d. Use %.0f ms\n", GetLastError(), difftime(clock(), eachTime));
	}
	
	eachTime = clock();

	hSys = CreateFileA("\\??\\KTJLL_SuperRun", GENERIC_READ | GENERIC_WRITE, 0,
	                   NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hSys == INVALID_HANDLE_VALUE) {
		NtUnloadDriver(&RegPath);
		ReleaseReg(hKey);
		printf("[ ERROR ] Cannot open driver. Error: %d. Use %.0f ms\n", GetLastError(), difftime(clock(), eachTime));
		//sprintf(errorBuffer, "无法打开服务 请不要打开多份本程序! 错误码: %d", GetLastError());
		//MessageBox(NULL, errorBuffer, "", MB_OK | MB_ICONERROR);
		//return 0;
	}

	if (!GetOriginDataFromNtOsKrnlImage()){
		printf("[ ERROR ] Cannot get data. Use %.0f ms\n", difftime(clock(), eachTime));
	} else {
		printf("[ INIT ] Get data done. Use %.0f ms\n", difftime(clock(), eachTime));
	}
	eachTime = clock();

	MSG msg;
	if (!InitWindow(&msg, hInstance, startTime, eachTime)){
		CloseHandle(hSys);
		NtUnloadDriver(&RegPath);
		ReleaseReg(hKey);
	}
	
	printf("[ INIT ] Create window done. Use %.0f ms\n", difftime(clock(), eachTime));
	
	GetOriginSSSDTData();

	DWORD dwReturn;
	PQUERY_DRIVERS_INFORMATION pQinf = (PQUERY_DRIVERS_INFORMATION)malloc(sizeof(QUERY_DRIVERS_INFORMATION));
	if(DeviceIoControl(hSys, CTL_CODE_QUERY_DRIVER_INFORMATION, NULL, 0, pQinf, sizeof(QUERY_DRIVERS_INFORMATION), &dwReturn, NULL)){
		for (int i=0;i<pQinf->numberOfDrivers;i++){
			if(_wcsnicmp(pQinf->infos[i].Name, L"pcw.sys", sizeof(pQinf->infos[i].Name)) == 0){
				GetOriginDataFromPcwImage(pQinf->infos[i].Base);
			}

			if (_wcsnicmp(pQinf->infos[i].Name, L"FltMgr.sys", sizeof(pQinf->infos[i].Name)) == 0){
				GetOriginDataFromFltMgrImage(pQinf->infos[i].Base);
			}
		}
	} else {
		int a = GetLastError();
	}
	
	printf("[ INIT ] All done. Use %.0f ms\n", difftime(clock(), startTime));

	while (GetMessage(&msg, NULL, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}
	
	eachTime = clock();

	DestroyWindow(hThreadWnd);
	DestroyWindow(hHandleWnd);
	DestroyWindow(hWindowWnd);
	DestroyWindow(hModuleWnd);

	DeleteObject(Font);

	CloseHandle(hSys);
	hKey = InitReg(Path);
	NtUnloadDriver(&RegPath);
	ReleaseReg(hKey);
	
	printf("[ CLEAN ] Clean up done. Use %.0f ms\n", difftime(clock(), eachTime));

	return (int)msg.wParam;
}

int main(int argc, char** argv) {
    return WinMain(GetModuleHandle(NULL), NULL,
                   GetCommandLineA(), SW_SHOWDEFAULT);
}