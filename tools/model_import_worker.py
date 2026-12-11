"""Export a bundled checkpoint to a fixed-size FP16 ONNX model."""
from pathlib import Path

from export_model import export_model
from worker_protocol import read_json, run_worker, send_json


def serve(stream):
    request = read_json(stream)
    weights = Path(request['weights']).resolve(strict=True)
    if weights.suffix.lower() != '.pt':
        raise ValueError('Choose a .pt checkpoint')
    output = export_model(str(weights), request['size'], fixed=True,
                          omni_source=request.get('omni_source', ''), half=True)
    if output.resolve() != weights.with_suffix('.onnx'):
        raise ValueError('The exporter did not write the expected ONNX path')
    send_json(stream, {'status': 'ready'})


if __name__ == '__main__':
    run_worker(serve, __doc__)
