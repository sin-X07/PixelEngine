"""Refine six live head mask contours against the original 512px artwork.

The source is the artist-authored head selection, not an ellipse. Find the
nearby visible colour boundary on each normal, constrain and smooth offsets,
then rasterize a high resolution edge and intersect the character silhouette.
Never modify the rendered character/outline textures. Use --output for review.
"""
import argparse
from pathlib import Path

import cv2
import numpy as np
from scipy.ndimage import gaussian_filter1d, map_coordinates
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
SPRITES = ROOT / 'assets/cs2d/sprites'
W = 512
CUTOFF = 25  # original outline generator: alpha > 24

def refine(body, prior):
    binary = (prior >= CUTOFF).astype(np.uint8)
    contours, _ = cv2.findContours(binary, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)
    points = max(contours, key=cv2.contourArea)[:, 0].astype(np.float64)
    smooth = np.column_stack([gaussian_filter1d(points[:, i], 1.8, mode='wrap') for i in range(2)])
    tangents = np.roll(smooth, -3, axis=0) - np.roll(smooth, 3, axis=0)
    tangents /= np.maximum(np.linalg.norm(tangents, axis=1)[:, None], 1e-9)
    normal = np.column_stack([-tangents[:, 1], tangents[:, 0]])
    probe = smooth + normal * 4
    inside = map_coordinates(binary.astype(float), [probe[:, 1], probe[:, 0]], order=0, mode='constant')
    if inside.mean() > .5:
        normal = -normal
    # LAB contrast across the potential edge; the strong prior prevents a
    # helmet seam or scarf pattern several pixels inside becoming a boundary.
    lab = cv2.cvtColor(body[:, :, :3], cv2.COLOR_RGB2LAB).astype(np.float64)
    lab = cv2.GaussianBlur(lab, (0, 0), 1.0)
    offsets = np.arange(-4., 4.01, .5)
    scores = []
    for off in offsets:
        a = smooth + normal * (off - 1.4)
        b = smooth + normal * (off + 1.4)
        va = np.stack([map_coordinates(lab[:, :, k], [a[:,1], a[:,0]], order=1, mode='nearest') for k in range(3)], axis=1)
        vb = np.stack([map_coordinates(lab[:, :, k], [b[:,1], b[:,0]], order=1, mode='nearest') for k in range(3)], axis=1)
        strength = np.linalg.norm(va-vb, axis=1)
        scores.append(strength - 1.8 * abs(off) - .6 * off**2)
    scores = np.array(scores)
    best = offsets[np.argmax(scores, axis=0)]
    best = gaussian_filter1d(best, 12.0, mode='wrap')
    # Keep the annotation's overall shape, only shift into its visible edge.
    contour = smooth + normal * best[:, None]
    contour = np.column_stack([gaussian_filter1d(contour[:, i], 2.5, mode='wrap') for i in range(2)])
    hi = np.zeros((W*4,W*4),np.uint8)
    cv2.fillPoly(hi, [np.rint((contour+.5)*4).astype(np.int32)], 255)
    # Use pixel-centre coverage, not an extra anti-aliased outside fringe.
    mask = (cv2.resize(hi,(W,W),interpolation=cv2.INTER_AREA) >= 128).astype(np.uint8)*255
    mask[body[:,:,3] < CUTOFF] = 0
    return mask

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--prior',type=Path,required=True)
    ap.add_argument('--output',type=Path,required=True)
    args=ap.parse_args()
    body=np.array(Image.open(SPRITES/'player_sheet.png').convert('RGBA'))
    prior=np.array(Image.open(args.prior).convert('RGBA'))
    assert body.shape == prior.shape == (1024,3072,4)
    result=prior.copy()
    for row in range(2):
        for col in range(3):
            ys=slice(row*W,(row+1)*W); xs=slice(col*W,(col+1)*W)
            a=body[ys,xs]; old=prior[ys,xs,3]
            mask=refine(a,old)
            result[ys,xs,:3]=255
            result[ys,xs,3]=mask
            print(row,col,int((old>=CUTOFF).sum()),int((mask>=CUTOFF).sum()),int(((old>=CUTOFF)!=(mask>=CUTOFF)).sum()))
    args.output.parent.mkdir(parents=True,exist_ok=True)
    Image.fromarray(result,'RGBA').save(args.output)

if __name__=='__main__': main()
