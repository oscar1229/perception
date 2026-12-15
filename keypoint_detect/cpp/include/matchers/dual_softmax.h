/** @file matchers/dual_softmax.h
 *  Model-free descriptor matching: dual-softmax followed by mutual maxima.
 */
#ifndef DUAL_SOFTMAX_H
#define DUAL_SOFTMAX_H

#include "matchers/base.h"

class DualSoftmax : public Matcher {
public:
    explicit DualSoftmax(float filter_threshold = 0.01f, float inv_temperature = 20.0f);
    Matches match(const Features& feats0, const Features& feats1) const override;

private:
    float filter_threshold_;
    float inv_temperature_;
};

#endif  // DUAL_SOFTMAX_H
