"""Draws ui/texture-upload/*.png, the texture upload window's icons: rotate left and right, flip across and down. The same
line art as the photo mode's (make_photo_icons.py).
    python tools/make_upload_icons.py
"""
import os
from PIL import Image, ImageOps
import make_photo_icons as base

base.OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ui', 'texture-upload')

# An open ring ending in an arrow head, turning left; mirrored for right.
i = base.Icon()
i.arc(12, 13, 8, -150, 150)
i.line((4, 4), (4, 9.5), (9.5, 9.5))
left = i.image.copy()
i.save('left')
i.image = ImageOps.mirror(left)
i.save('right')

# Two triangles either side of a dashed line.
i = base.Icon()
i.line((9, 6), (9, 18), (3, 18), (9, 6))
i.line((15, 6), (15, 18), (21, 18), (15, 6))
across = i.image.copy()
i.save('mirror')
i.image = across.rotate(-90)
i.save('flip')
