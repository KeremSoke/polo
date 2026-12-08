/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Compiz's Airplane as an open and close animation: the window folds into a
 * paper airplane and flies to the pointer, or flies in from it and unfolds.
 * Each view of the window gets its own grid of the folded pieces, its cells
 * drawn back to front, so it needs the GL renderer.
 */

namespace Polo.Effects {
    private class Folding {
        public static bool fold (Backend.View view, Polo.Fx.Airplane plane, float alpha) {
            double x, y;
            int width, height;
            view.get_position (out x, out y);
            view.get_size (out width, out height);
            if (width <= 0 || height <= 0) {
                return true;
            }
            uint cols, rows;
            plane.grid_size (x, y, width, height, out cols, out rows);
            if (cols * rows > Polo.Fx.GRID_MAX_VERTICES) {
                return false;
            }
            var grid = Polo.Fx.Grid.create (cols, rows);
            if (grid == null) {
                return false;
            }
            var order = new uint32[(cols - 1) * (rows - 1)];
            uint n = plane.fill_grid (x, y, width, height, grid, order);
            if (!view.set_deformation (grid.vertices, cols, rows) ||
                !view.set_deformation_order (order[0 : n])) {
                return false;
            }
            view.set_alpha (alpha);
            return true;
        }
    }

    public class AirplaneEffect : WindowAnimationEffect {
        private Polo.Fx.Airplane plane;
        private unowned FoldTarget? folding = null;

        public AirplaneEffect (Policy.WindowAnimation animation, Polo.Fx.Airplane plane) {
            base (animation);
            this.plane = plane;
        }

        public override void start (Target target) {
            folding = target as FoldTarget;
        }

        public override bool apply (Target target) {
            if (folding == null) {
                return false;
            }
            plane.progress = 1.0 - animation.shown;
            return folding.show_folded (plane);
        }

        public override bool is_done () {
            return folding == null || animation.done;
        }

        public override void cancel () {
            folding = null;
        }
    }
}
