// File được sinh tự động bởi train_and_export.py
#ifndef DECISION_TREE_MODEL_H
#define DECISION_TREE_MODEL_H

typedef enum {
    STATE_NORMAL = 0,
    STATE_DRY_RUN = 1,
    STATE_BLOCKAGE = 2
} PumpClass_t;

static inline PumpClass_t dt_predict(float u, float i, float p_elec, float flow, float press) {
    if (flow <= 4.9251f) {
        if (i <= 0.8977f) {
            return STATE_DRY_RUN; // samples=1164
        } else {
            return STATE_BLOCKAGE; // samples=873
        }
    } else {
        return STATE_NORMAL; // samples=1164
    }
}

#endif // DECISION_TREE_MODEL_H