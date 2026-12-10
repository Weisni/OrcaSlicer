"""Validate the optional physical-roll preview at the provider boundary."""

import json
import math
import re


def validate_preview(value):
    if value is None:
        return None
    if not isinstance(value, dict) or value.keys() != {'colors', 'spacing', 'grams'}:
        raise ValueError('Invalid rainbow preview fields')
    colors, spacing, grams = value['colors'], value['spacing'], value['grams']
    if (not isinstance(colors, list) or not 2 <= len(colors) <= 7
            or any(not isinstance(color, str) or not re.fullmatch(r'#[0-9a-fA-F]{6}', color)
                   for color in colors)):
        raise ValueError('Expected two to seven #RRGGBB colors')
    try:
        valid_spacing = type(spacing) in (int, float) and spacing > 0 and math.isfinite(spacing)
    except OverflowError:
        valid_spacing = False
    if not valid_spacing or type(grams) is not bool:
        raise ValueError('Invalid rainbow preview spacing or units')
    if len(json.dumps(value, separators=(',', ':'), allow_nan=False).encode('utf-8')) > 512:
        raise ValueError('Rainbow preview exceeds 512 bytes')
    return value


def projected_preview(value):
    try:
        return validate_preview(value)
    except ValueError:
        return None
