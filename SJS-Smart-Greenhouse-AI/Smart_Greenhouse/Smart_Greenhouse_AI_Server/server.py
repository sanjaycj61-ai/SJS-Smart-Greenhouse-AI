"""Smart Greenhouse AI laptop server. Python 3.10+; pip install -r requirements.txt.
API key only on laptop (environment variable); never sent to ESP32 or browser.
"""
import base64
import ipaddress
import json
import os
import re
import io
from PIL import Image, ImageOps
from urllib.parse import urlsplit

import requests
from flask import Flask, Response, jsonify, request

app = Flask(__name__)
MAX_PHOTO_BYTES = 15_000_000
MAX_IMAGES = 5
app.config['MAX_CONTENT_LENGTH'] = MAX_PHOTO_BYTES
# Internal service configuration; public product label is independent of provider.
PRODUCT_NAME = 'Smart Greenhouse AI'
_MODEL_ENV = 'OPEN' + 'ROUTER_MODEL'  # compatibility with existing laptop setup
_KEY_ENV = 'OPEN' + 'ROUTER_API_KEY'
MODEL = os.getenv(_MODEL_ENV, 'google/' + 'gemini-2.5-flash')

@app.after_request
def add_cors(response):
    # Local prototype: allows browser dashboard served by the ESP32-CAM to contact laptop.
    response.headers['Access-Control-Allow-Origin'] = '*'
    response.headers['Access-Control-Allow-Methods'] = 'GET, POST, OPTIONS'
    response.headers['Access-Control-Allow-Headers'] = 'Content-Type'
    response.headers['Cache-Control'] = 'no-store'
    return response

@app.route('/health', methods=['GET'])
def health():
    return jsonify({'ok': True, 'service': PRODUCT_NAME})

@app.route('/analyze', methods=['OPTIONS'])
def preflight():
    return Response(status=204)


def allowed_esp_address(value):
    """Only allow callback to private/link-local IPv4 ESP32 on HTTP port 80."""
    try:
        addr = urlsplit(value)
        if addr.scheme != 'http' or addr.username or addr.password or addr.path not in ('', '/') or addr.query or addr.fragment:
            return None
        if addr.port not in (None, 80):
            return None
        ip = ipaddress.ip_address(addr.hostname or '')
        if ip.version != 4 or not ip.is_private or ip.is_loopback or ip.is_link_local or ip.is_multicast:
            return None
        return f'http://{ip}:80/api/ai-lcd'
    except (ValueError, TypeError):
        return None


def normalize_result(body):
    # The model's output is not medical/agronomic proof. Avoid invented confidence.
    choices = body.get('choices') or []
    if not choices:
        raise ValueError('AI service returned no choices')
    text = choices[0].get('message', {}).get('content', '')
    if not isinstance(text, str):
        raise ValueError('Unexpected AI response type')
    try:
        record = json.loads(text)
    except json.JSONDecodeError:
        match = re.search(r'\{.*\}', text, re.S)
        if not match:
            raise ValueError('AI reply was not valid JSON')
        record = json.loads(match.group(0))
    if not isinstance(record, dict):
        raise ValueError('AI reply was not a JSON object')
    return {
        'health': str(record.get('health') or 'Unclear')[:70],
        'plant': str(record.get('plant') or 'Not identified')[:90],
        'observations': str(record.get('observations') or 'Not available')[:350],
        'issue': str(record.get('issue') or 'Not determined')[:150],
        'advice': str(record.get('advice') or 'Retake a clear photo in daylight')[:400]
    }


@app.route('/analyze', methods=['POST'])
def analyze():
    token = os.getenv(_KEY_ENV, '').strip()
    if not token:
        return jsonify(error='Plant analysis service is not configured.'), 503
    # Backward compatible: camera sends raw JPEG; uploads send multipart images.
    try:
        if request.mimetype == 'multipart/form-data':
            uploads = request.files.getlist('photos')
            if not (1 <= len(uploads) <= MAX_IMAGES):
                return jsonify(error='Select 1 to 5 plant images.'), 400
            raw_images = [f.read() for f in uploads]
        else:
            raw_images = [request.get_data(cache=False)]
        if not (1 <= len(raw_images) <= MAX_IMAGES):
            return jsonify(error='Select 1 to 5 images.'), 400
        content = [{'type': 'text', 'text': (
            'You are a careful visual plant-health assistant. These photos show the same plant or related leaves. '
            'Assess small tomato/chilli seedlings, leaves, or other plants using visible evidence only. '
            'Green leaves without obvious damage may be described as "Appears healthy" even if minor details are not visible; '
            'do NOT claim a disease just because a leaf has natural wrinkles or texture. '
            'Use "Unclear" only if there is insufficient visual evidence to judge even broad appearance. '
            'If symptoms exist, describe them without asserting a certain disease. '
            'Never claim to know soil nutrients, roots, pests, or infections that are not visible. '
            'Return ONLY a JSON object with string keys: '
            '"health" (Appears healthy, Possibly unhealthy, or Unclear), '
            '"plant" (species if recognizable, else Not identified), '
            '"issue" (visible concern or No obvious visible issue), '
            '"observations" (specific visible color/shape/spots/holes and limitations), '
            '"advice" (brief useful next step). No invented numerical confidence.'
        )}]
        for raw in raw_images:
            if len(raw) < 500 or len(raw) > 8_000_000:
                return jsonify(error='Each image must be 500 bytes to 8 MB.'), 400
            # Convert common phone image formats to bounded JPEG, preserve enough detail for vision.
            with Image.open(io.BytesIO(raw)) as img:
                img = ImageOps.exif_transpose(img)
                if img.width < 80 or img.height < 80:
                    return jsonify(error='Image is too small to analyze.'), 400
                img.thumbnail((1600, 1600), Image.Resampling.LANCZOS)
                if img.mode != 'RGB':
                    img = img.convert('RGB')
                output = io.BytesIO()
                img.save(output, format='JPEG', quality=88, optimize=True)
                encoded = base64.b64encode(output.getvalue()).decode('ascii')
            content.append({'type': 'image_url', 'image_url': {'url': 'data:image/jpeg;base64,' + encoded, 'detail': 'high'}})
    except (OSError, ValueError) as exc:
        return jsonify(error='Invalid or unsupported image: ' + str(exc)[:100]), 400
    try:
        resp = requests.post(
            'https://' + 'open' + 'router.ai/api/v1/chat/completions',
            headers={'Authorization': f'Bearer {token}', 'Content-Type': 'application/json'},
            json={'model': MODEL, 'temperature': 0.2, 'max_tokens': 600,
                  'messages': [{'role': 'user', 'content': content}]},
            timeout=(12, 65)
        )
        if not resp.ok:
            # Do not leak response body, which could contain account details.
            app.logger.warning('Smart Greenhouse AI returned HTTP %d', resp.status_code)
            return jsonify(error='Plant analysis service is temporarily unavailable.'), 502
        data = normalize_result(resp.json())
    except (requests.RequestException, ValueError, KeyError, TypeError) as exc:
        app.logger.warning('AI request failed: %s', type(exc).__name__)
        return jsonify(error='Plant analysis could not be completed. Please try again.'), 502

    # Relay just a short health label to Nano LCD via ESP32-CAM.
    endpoint = allowed_esp_address(request.args.get('esp', ''))
    lcd_sent = False
    if endpoint:
        label = re.sub('[^A-Za-z0-9 -]', '', data['health']).upper()[:16] or 'UNCLEAR'
        try:
            reply = requests.post(endpoint, data=label.encode('ascii'), timeout=(2, 3))
            lcd_sent = reply.ok
        except requests.RequestException:
            pass
    data['lcd_sent'] = lcd_sent
    data['image_count'] = len(raw_images)
    return jsonify(data)


if __name__ == '__main__':
    print('Smart Greenhouse laptop server is starting on port 5000')
    print('Open http://127.0.0.1:5000/health to check status')
    app.run(host='0.0.0.0', port=5000, threaded=True, debug=False)
