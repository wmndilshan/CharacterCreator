"""Conservative socket registration from a matching frontal native PhotoMatch render."""
import numpy as np
import likeness_mp as mp


def socket_shifts(photo, render, camera, centers, observations):
    """Return head-space translations in metres, or None on ambiguous evidence.

    Match *paired* lid midpoints and canthi. Opposite motions of the two
    margins cancel, so neither lid separation nor iris position drives rest
    geometry. Require agreement with and without eyes in the alignment.
    """
    R = np.asarray(camera["R"])
    if R[2, 2] < np.cos(np.radians(12)):
        return None
    if not all(np.isfinite(p[mp.ALL]).all() and mp.iod(p) >= 60 for p in (photo, render)):
        return None
    fixed = sorted(set(mp.INTERIOR) - set(mp.REGIONS["eyes"]))
    aligned = mp.umeyama(render[fixed], photo[fixed])(render)
    if np.sqrt(np.mean(np.sum((aligned[fixed] - photo[fixed]) ** 2, axis=1))) > .03 * mp.iod(photo):
        return None
    check = mp.umeyama(render[mp.INTERIOR], photo[mp.INTERIOR])(render)
    shifts = []
    for side, start in (("Left", 16), ("Right", 0)):
        if any(not 0 <= bs.get("eyeBlink" + side, 1.) <= .4 for bs in observations):
            return None
        # Each MP loop runs outer -> lower -> inner -> upper -> outer.
        loop = mp.REGIONS["eyes"][start:start + 16]

        def anchors(p):
            q = p[loop]
            return np.vstack((q[[0, 8]], .5 * (q[1:8] + q[15:8:-1])))

        for p in (photo, aligned):
            q = p[loop]
            width = np.linalg.norm(q[8] - q[0])
            if not .22 < width / mp.iod(photo) < .40 or not .12 < (q[4, 1] - q[12, 1]) / width < .5:
                return None
        residual = anchors(photo) - anchors(aligned)
        delta = np.median(residual, axis=0)
        if np.linalg.norm(delta) > .04 * mp.iod(photo):
            return None
        # Invert perspective at the approximate anterior globe surface.
        # A single view supports only a bounded in-plane displacement.
        f = camera["f_px"]
        z = (R @ centers[len(shifts)])[2] + .012
        scale = f / (f / camera["sc"] - z)
        delta *= min(1., .001 * scale / max(np.linalg.norm(delta), 1e-9))
        # The component along the proposed direction that minimises each
        # group's squared error is its mean projected residual. Stop at
        # the most conservative such optimum across both registrations.
        direction = delta / max(np.linalg.norm(delta), 1e-9)
        distance = np.linalg.norm(delta)
        for view in (aligned, check):
            error = (photo - view)[loop]
            for group in ([0, 8], range(1, 8), range(9, 16)):
                e = error[list(group)]
                distance = min(distance, float(e.mean(axis=0) @ direction))
        if distance < .0002 * scale:
            return None
        delta = direction * distance
        shifts.append(R.T @ [delta[0] / scale, -delta[1] / scale, 0.])
    # The OBJ writer stores micrometres. Quantise once per socket so
    # rounding cannot shear adjacent lining triangles independently.
    return np.round(shifts, 6)


def socket_field(vertices, centers, shifts):
    """Rigid globe, margins and lining with a C1 taper into adjacent skin."""
    field = np.zeros_like(vertices)
    for center, shift in zip(centers, shifts):
        radius = np.linalg.norm(vertices - center, axis=1)
        # Keep the rear lining and its attachments rigid out to 18 mm.
        # End the blend at 22 mm, before the nasal bridge.
        t = np.clip((.022 - radius) / .004, 0., 1.)
        field += (t * t * (3 - 2 * t))[:, None] * shift
    return field
