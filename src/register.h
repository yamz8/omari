#pragma once

#include <atomic>

#include "volume.h"

namespace scan {

// What fitting a second scan to the first found.
struct Fit {
    // Why it couldn't, as a code the window turns into a sentence; empty when
    // it fitted:
    //   cancelled  stopped before it was done
    //   flat       one of the scans holds a single value, so there is nothing to fit by
    //   overlap    too little of the first lies inside the second to judge by
    //   bounds     the best it found was at the edge of how far it looks
    //              (50 mm along an axis, 30 degrees about one)
    //   unrelated  the pictures share too little to say where one lies on the other
    //   no-gain    nothing fits better than where the files place them
    QString failure;
    // The movement found, from where the files place the second; nothing
    // unless it fitted.
    Rigid moved;
    // The same movement, for reading: how far the first scan's centre moved,
    // in millimeters along left, posterior and superior, and how far in all;
    // the turn about each of those axes in degrees, applied about x, then y,
    // then z, and the single angle the whole turn comes to.
    double shift[3] = {0, 0, 0};
    double distance = 0;
    double degrees[3] = {0, 0, 0};
    double angle = 0;
    // How alike the two are, as normalized mutual information (1 when they
    // say nothing of each other, 2 when each says all of the other), where
    // the files place them and as fitted, measured the same way at the
    // finest level.
    double before = 0, after = 0;
    // The part of the first scan the second reaches, as fitted, from 0 to 1.
    double overlap = 0;
    int evaluations = 0;
    double seconds = 0;
    bool fitted() const { return failure.isEmpty(); }
};

// Finds the rigid movement (three turns, three shifts) that best lays
// `moving` (its first volume) on `fixed`, by the normalized mutual
// information of the two, so that scans of different contrasts (T1, T2,
// FLAIR, a functional run) fit as well as alike ones. It starts where the
// files place them, or from their centres when they don't say, and turns
// about the first's centre. It works coarse to fine on smoothed, smaller
// copies, with a search that gives the same answer every time. It never
// hands back a poor fit as one: unless the fit is clearly better than where
// the files place them, it says why not and moves nothing. `cancel`, when
// set, stops it within a few milliseconds. Safe off the GUI thread.
Fit fitRigid(const Volume &moving, const Volume &fixed, const std::atomic_bool *cancel = nullptr);

}
