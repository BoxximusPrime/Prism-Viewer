"""Decision fixture: compare max-receiver benefit with conservative 16x16 tile maxima.

Synthetic screen rectangles, not a measurement of visible fragments or viewer cost.
"""
import json

def maximum(rectangles):
    return max(((x1-x0)*(y1-y0)*weight for x0,y0,x1,y1,weight in rectangles), default=0.)

def tiled(rectangles, size=16):
    cells=[0.]*(size*size)
    for x0,y0,x1,y1,weight in rectangles:
        for y in range(size):
            for x in range(size):
                if x/size<x1 and (x+1)/size>x0 and y/size<y1 and (y+1)/size>y0:
                    cells[y*size+x]=max(cells[y*size+x],weight)
    return sum(cells)/(size*size)

def main():
    a=(0.,0.,.25,.25,1.)
    b=(.75,.75,1.,1.,.5)
    duplicate=[a,a,a]
    disjoint=[a,b]
    overlap=[a,(.125,0.,.375,.25,.5)]
    assert maximum(duplicate)==tiled(duplicate)==.0625
    assert maximum(disjoint)==.0625 and tiled(disjoint)==.09375
    assert maximum(overlap)==.0625 and tiled(overlap)==.078125
    # Two narrow separated bounds in a tile: tile inclusion exaggerates their area.
    thin=[(.001,.001,.002,.05,1.),(.04,.001,.041,.05,1.)]
    assert tiled(thin)>sum(maximum([r]) for r in thin)*30
    cases={name:{"maximum":maximum(rects),"tile16":tiled(rects)} for name,rects in
           [("duplicates",duplicate),("disjoint",disjoint),("overlap",overlap),("thin",thin)]}
    print(json.dumps(cases,indent=2))
    print("PASS: tile union resolves disjoint undercount but magnifies sub-tile bounds; max remains duplicate-stable")
if __name__=="__main__":main()
