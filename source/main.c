// readDS - an audiobook player for Nintendo 3DS homebrew, held sideways like a book.
#include <3ds.h>
#include <citro2d.h>
#include <stdio.h>

#include "app.h"
#include "art.h"
#include "decoder.h"
#include "gfx.h"
#include "gfx_3ds.h"
#include "player.h"
#include "store.h"

u32 __stacksize__ = 96 * 1024;

// ------------------------------------------------------------------------------------------------
// Lid-closed listening.
//
// The built-in Nintendo 3DS Sound app keeps playing with the lid shut only through headphones
// (the speakers are muted when the console is closed). Homebrew gets the same result by refusing
// the system's sleep request while audio is playing through headphones. With sleep refused the
// console does NOT turn its screens off by itself, so we switch the backlights off ourselves.
// ------------------------------------------------------------------------------------------------

static bool have_gsplcd, have_ptmu;
static bool awake_mode;   // sleep currently refused
static bool screens_dark; // we turned the backlights off

static bool shell_open(void)
{
	u8 state = 1;
	if (!have_ptmu || R_FAILED(PTMU_GetShellState(&state))) return true;
	return state != 0;
}

static void screens_set_dark(bool dark)
{
	if (dark == screens_dark || !have_gsplcd) return;
	if (dark) GSPLCD_PowerOffAllBacklights();
	else GSPLCD_PowerOnAllBacklights();
	screens_dark = dark;
}

static void awake_set(bool on)
{
	if (on == awake_mode) return;
	if (on) {
		aptSetSleepAllowed(false);
	} else {
		// Light the screens before allowing sleep: if the lid is shut, allowing sleep puts
		// the console to sleep immediately.
		screens_set_dark(false);
		aptSetSleepAllowed(true);
	}
	awake_mode = on;
}

static void power_update(bool open)
{
	bool phones = osIsHeadsetConnected();
	// Lid shut without headphones: nothing would be audible, so pause (and let the console sleep).
	if (!open && !phones && player_active()) player_set_paused(true);

	// Auto shutoff: once its countdown (started when the lid closed) runs out, the app has
	// paused audio, and from then until the lid opens nothing may keep the console awake.
	// Allowing sleep with the lid shut puts it to sleep at once, which saves the battery.
	app_lid(open, osGetTime());
	// Paused with a shoulder button while shut: stay awake so the same button can start it
	// again (a sleeping console can't see it).
	bool want_awake = !app_shutoff_fired() && ((player_active() && (open || phones)) || (!open && app_hold_awake()));
	awake_set(want_awake);
	if (awake_mode) screens_set_dark(!open);
}

static void apt_hook(APT_HookType type, void* param)
{
	(void)param;
	// Never leave the screens dark when the system takes over (HOME menu, sleep, exit).
	if (type == APTHOOK_ONSUSPEND || type == APTHOOK_ONSLEEP || type == APTHOOK_ONEXIT) screens_set_dark(false);
}

// ------------------------------------------------------------------------------------------------

static unsigned map_keys(u32 k)
{
	unsigned o = 0;
	if (k & (KEY_L | KEY_ZL)) o |= K_L;
	if (k & (KEY_R | KEY_ZR)) o |= K_R;
	if (k & KEY_START) o |= K_START;
	if (k & KEY_SELECT) o |= K_SELECT;
	if (k & KEY_TOUCH) o |= K_TOUCH;
	return o;
}

static void render(C3D_RenderTarget* top, C3D_RenderTarget* bottom)
{
	if (!C3D_FrameBegin(C3D_FRAME_SYNCDRAW)) return;
	gfx3ds_frame();
	bool lefty = settings.lefty;
	C2D_TargetClear(top, C2D_Color32(0, 0, 0, 0xFF));
	C2D_SceneBegin(top);
	gfx3ds_portrait(400, lefty);
	app_draw_art();
	C2D_TargetClear(bottom, C2D_Color32(0x0E, 0x0E, 0x12, 0xFF));
	C2D_SceneBegin(bottom);
	gfx3ds_portrait(320, lefty);
	app_draw_menu();
	C2D_ViewReset();
	gfx3ds_frame_end();
	C3D_FrameEnd(0);
}

int main(void)
{
	gfxInitDefault();
	gfxSet3D(false);
	// Four times citro3d's default command buffer, and room for ~16k quads of vertices:
	// the default command buffer overflowed (a svcBreak crash) on busy frames.
	C3D_Init(4 * C3D_DEFAULT_CMDBUF_SIZE);
	C2D_Init(16384);
	C2D_Prepare();
	C3D_RenderTarget* top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
	C3D_RenderTarget* bottom = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
	gfx3ds_init();

	osSetSpeedupEnable(true); // New 3DS: use the faster CPU mode for decoding
	have_ptmu = R_SUCCEEDED(ptmuInit());
	have_gsplcd = R_SUCCEEDED(gspLcdInit());

	dec_init();
	store_init();
	// Start the DSP once, up front: starting it later with the lid already shut can stay silent.
	bool sound_ok = player_init();
	art_init();
	app_init(sound_ok);

	aptHookCookie cookie;
	aptHook(&cookie, apt_hook, NULL);

	while (aptMainLoop()) {
		hidScanInput();
		bool open = shell_open();
		Input in = {0};
		u32 down = hidKeysDown(), held = hidKeysHeld(), up = hidKeysUp();
		if (!open) {
			// Lid shut: ignore every button so nothing skips by accident in a pocket or bag,
			// unless the user gave the shoulder buttons (the only ones reachable on a closed
			// console) a job for when it is shut. The app decides what each one does.
			u32 mask = settings.lid_mode != LID_NONE ? (KEY_L | KEY_R | KEY_ZL | KEY_ZR) : 0;
			down &= mask; held &= mask; up &= mask;
		}
		in.down = map_keys(down);
		in.held = map_keys(held);
		in.up = map_keys(up);
		if (held & KEY_TOUCH) {
			// The touch screen reports landscape coordinates; turn them the same way as the picture.
			touchPosition tp;
			hidTouchRead(&tp);
			if (!settings.lefty) {
				in.tx = tp.py;
				in.ty = 319 - tp.px;
			} else {
				in.tx = 239 - tp.py;
				in.ty = tp.px;
			}
		}

		if (!app_update(&in)) break;
		power_update(open);

		if (screens_dark) {
			// Nothing to draw; idle gently to save battery while audio keeps playing.
			svcSleepThread(50 * 1000000LL);
			continue;
		}
		render(top, bottom);
	}

	// Closing: save first, then stop the worker threads. Each wait is bounded so a thread
	// stuck on the SD card can never keep the app open.
	aptUnhook(&cookie);
	awake_set(false);
	screens_set_dark(false);
	app_shutdown();
	bool clean = art_exit();
	clean = player_exit() && clean;
	store_flush();
	(void)clean;

	if (have_gsplcd) gspLcdExit();
	if (have_ptmu) ptmuExit();
	gfx3ds_exit();
	C2D_Fini();
	C3D_Fini();
	gfxExit();
	return 0;
}
