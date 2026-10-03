/*
 * OpenTyrian: A modern cross-platform port of Tyrian
 * Copyright (C) The OpenTyrian Development Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */
#include "video.h"

#include "keyboard.h"
#include "logging.h"
#include "palette.h"
#include "video_scale.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

bool fullscreen_enabled = false;
static SDL_Rect last_output_rect = { 0, 0, vga_width, vga_height };

SDL_Surface *VGAScreen, *VGAScreenSeg;
SDL_Surface *VGAScreen2;
SDL_Surface *game_screen;

static ScalerFunction scaler_function;

#if defined(TARGET_ATARI)
// presents the 8 bpp game surfaces with an SDL blit
static SDL_Surface *blit_surface;
#endif

void init_video(void)
{
	if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0)
	{
		logFatal("Failed to initialize SDL video: %s", SDL_GetError());
		exit(EXIT_FAILURE);
	}

	SDL_WM_SetCaption("OpenTyrian", NULL);

	// Create the software surfaces that the game renders to. These are all 320x200x8 regardless
	// of the window size or monitor resolution.
	VGAScreen = VGAScreenSeg = SDL_CreateRGBSurface(SDL_SWSURFACE, vga_width, vga_height, 8, 0, 0, 0, 0);
	VGAScreen2 = SDL_CreateRGBSurface(SDL_SWSURFACE, vga_width, vga_height, 8, 0, 0, 0, 0);
	game_screen = SDL_CreateRGBSurface(SDL_SWSURFACE, vga_width, vga_height, 8, 0, 0, 0, 0);

	// The game code writes to surface->pixels directly without locking, so make sure that we
	// indeed created software surfaces that support this.
	assert(!SDL_MUSTLOCK(VGAScreen));
	assert(!SDL_MUSTLOCK(VGAScreen2));
	assert(!SDL_MUSTLOCK(game_screen));

#if defined(TARGET_ATARI)
	blit_surface = SDL_CreateRGBSurfaceFrom(VGAScreen->pixels, vga_width, vga_height, 8, VGAScreen->pitch, 0, 0, 0, 0);
#endif

	JE_clr256(VGAScreen);

	if (!init_scaler(scaler, fullscreen_enabled) &&  // try desired scaler and desired fullscreen state
	    !init_any_scaler(fullscreen_enabled) &&      // try any scaler in desired fullscreen state
	    !init_any_scaler(!fullscreen_enabled))       // try any scaler in other fullscreen state
	{
		logFatal("Failed to initialize any supported video mode.");
		exit(EXIT_FAILURE);
	}
}

void deinit_video(void)
{
	SDL_FreeSurface(VGAScreenSeg);
	SDL_FreeSurface(VGAScreen2);
	SDL_FreeSurface(game_screen);
#if defined(TARGET_ATARI)
	SDL_FreeSurface(blit_surface);
#endif

	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

void toggle_fullscreen(void)
{
	if (!init_scaler(scaler, !fullscreen_enabled) && // try new fullscreen state
	    !init_any_scaler(!fullscreen_enabled) &&     // try any scaler in new fullscreen state
	    !init_scaler(scaler, fullscreen_enabled))    // revert on fail
	{
		logFatal("Failed to initialize any supported video mode.");
		exit(EXIT_FAILURE);
	}
}

#if defined(TARGET_ATARI)
// drivers that cannot provide three buffers return two or one
#define BUFFERING_FLAGS SDL_TRIPLEBUF
#else
#define BUFFERING_FLAGS SDL_DOUBLEBUF
#endif

int can_init_scaler(unsigned int new_scaler, bool fullscreen)
{
	if (new_scaler >= scalers_count)
		return false;

	int w = scalers[new_scaler].width;
	int h = scalers[new_scaler].height;
	int flags = SDL_HWSURFACE | BUFFERING_FLAGS | (fullscreen ? SDL_FULLSCREEN : 0);

	// test each bitdepth
#if defined(TARGET_ATARI)
	// prefer the lowest depth: an 8 bpp mode writes the least to video memory
	for (uint bpp = 8; bpp <= 32; bpp += 8)
#else
	for (uint bpp = 32; bpp > 0; bpp -= 8)
#endif
	{
		uint temp_bpp = SDL_VideoModeOK(w, h, bpp, flags | (bpp == 8 ? SDL_HWPALETTE : 0));

		if ((temp_bpp == 32 && scalers[new_scaler].scaler32) ||
		    (temp_bpp == 16 && scalers[new_scaler].scaler16) ||
		    (temp_bpp == 8  && scalers[new_scaler].scaler8 ))
		{
			return temp_bpp;
		}
		else if (temp_bpp == 24 && scalers[new_scaler].scaler32)
		{
			// scalers don't support 24 bpp because it's a pain
			// so let SDL handle the conversion
			return 32;
		}
	}

	return 0;
}

bool init_scaler(unsigned int new_scaler, bool fullscreen)
{
	int w = scalers[new_scaler].width;
	int h = scalers[new_scaler].height;
	int bpp = can_init_scaler(new_scaler, fullscreen);
	// a hardware palette is only meaningful for an 8 bpp surface; asking for one
	// at a higher depth makes SDL interpose a shadow surface that costs a full
	// frame copy per flip and buys nothing, since the scalers convert palette
	// indices to true colour themselves
	int flags = SDL_HWSURFACE | BUFFERING_FLAGS | (bpp == 8 ? SDL_HWPALETTE : 0) | (fullscreen ? SDL_FULLSCREEN : 0);

	if (bpp == 0)
		return false;

	SDL_Surface *const surface = SDL_SetVideoMode(w, h, bpp, flags);

	if (surface == NULL)
	{
		logError("Failed to initialize %s video mode %dx%dx%d: %s", fullscreen ? "fullscreen" : "windowed", w, h, bpp, SDL_GetError());
		return false;
	}

	w = surface->w;
	h = surface->h;
	bpp = surface->format->BitsPerPixel;
	fullscreen = (surface->flags & SDL_FULLSCREEN) != 0;

	logInfo("Initialized %s video mode %dx%dx%d.", fullscreen ? "fullscreen" : "windowed", w, h, bpp);

	scaler = new_scaler;
	fullscreen_enabled = fullscreen;

	last_output_rect.w = w;
	last_output_rect.h = h;

	mark_palette_changed();

	switch (bpp)
	{
	case 32:
		scaler_function = scalers[scaler].scaler32;
		break;
	case 16:
		scaler_function = scalers[scaler].scaler16;
		break;
	case 8:
		scaler_function = scalers[scaler].scaler8;
		break;
	default:
		scaler_function = NULL;
		break;
	}

	if (scaler_function == NULL)
	{
		assert(false);
		return false;
	}

	JE_showVGA();

	return true;
}

bool can_init_any_scaler(bool fullscreen)
{
	for (int i = scalers_count - 1; i >= 0; --i)
		if (can_init_scaler(i, fullscreen) != 0)
			return true;

	return false;
}

bool init_any_scaler(bool fullscreen)
{
	// attempts all scalers from last to first
	for (int i = scalers_count - 1; i >= 0; --i)
		if (init_scaler(i, fullscreen))
			return true;

	return false;
}

void JE_clr256(SDL_Surface *screen)
{
	SDL_FillRect(screen, NULL, 0);
}

void JE_showVGA(void)
{
	scale_and_render_screen(VGAScreen);
	present_screen();
}

/** Scales a surface and copies it to the video surface without flipping it. */
void scale_and_render_screen(SDL_Surface *src_surface)
{
	assert(src_surface->format->BitsPerPixel == 8);

	SDL_Surface *dst_surface = SDL_GetVideoSurface();

#if defined(TARGET_ATARI)
	// the only 8 bpp scaler is a plain copy; SDL's blit copies the colour
	// indices unchanged only while both surfaces have the same palette
	if (dst_surface->format->BitsPerPixel == 8 && blit_surface != NULL)
	{
		const SDL_Palette *const screen_palette = dst_surface->format->palette;

		if (memcmp(blit_surface->format->palette->colors, screen_palette->colors, screen_palette->ncolors * sizeof(SDL_Color)) != 0)
			SDL_SetColors(blit_surface, screen_palette->colors, 0, screen_palette->ncolors);

		blit_surface->pixels = src_surface->pixels;
		SDL_BlitSurface(blit_surface, NULL, dst_surface, NULL);
		return;
	}
#endif

	// Do software scaling
	assert(scaler_function != NULL);
	
	// the video mode is requested with SDL_HWSURFACE, and SDL allows writing
	// to the pixels of a hardware surface only while it is locked
	const bool must_lock = SDL_MUSTLOCK(dst_surface);
	
	if (must_lock && SDL_LockSurface(dst_surface) == -1)
		return;
	
	scaler_function(src_surface, dst_surface);

	if (must_lock)
		SDL_UnlockSurface(dst_surface);
}

/** Flips what scale_and_render_screen() copied to the video surface. */
void present_screen(void)
{
	SDL_Flip(SDL_GetVideoSurface());
	
	apply_palette();
}

/** Maps a specified point in game screen coordinates to window coordinates. */
void mapScreenPointToWindow(Sint32 *const inout_x, Sint32 *const inout_y)
{
	*inout_x = (2 * *inout_x + 1) * last_output_rect.w / (2 * VGAScreen->w) + last_output_rect.x;
	*inout_y = (2 * *inout_y + 1) * last_output_rect.h / (2 * VGAScreen->h) + last_output_rect.y;
}

/** Maps a specified point in window coordinates to game screen coordinates. */
void mapWindowPointToScreen(Sint32 *const inout_x, Sint32 *const inout_y)
{
	*inout_x = (2 * (*inout_x - last_output_rect.x) + 1) * VGAScreen->w / (2 * last_output_rect.w);
	*inout_y = (2 * (*inout_y - last_output_rect.y) + 1) * VGAScreen->h / (2 * last_output_rect.h);
}

/** Scales a distance in window coordinates to game screen coordinates. */
void scaleWindowDistanceToScreen(Sint32 *const inout_x, Sint32 *const inout_y)
{
	*inout_x = (2 * *inout_x + 1) * VGAScreen->w / (2 * last_output_rect.w);
	*inout_y = (2 * *inout_y + 1) * VGAScreen->h / (2 * last_output_rect.h);
}
