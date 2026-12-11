"""Export a YOLO11, YOLO26 or YOLO-Omni raw detection model and verified I/O manifest."""
import argparse
import hashlib
import json
import os
from pathlib import Path
from omni_support import class_names, model_family, select_raw_detection, use_source


def export_model(weights, size, fixed=False, omni_source='', half=False):
    if size < 32 or size > 1024 or size % 32:
        raise ValueError('Size must be 32..1024 in multiples of 32')
    use_source(omni_source)
    os.environ.setdefault('TORCH_FORCE_NO_WEIGHTS_ONLY_LOAD', '1')
    from ultralytics import YOLO
    import onnx
    if half:
        import torch
        if not torch.cuda.is_available():
            raise ValueError('FP16 checkpoint export requires a CUDA-enabled PyTorch environment')
    model = YOLO(weights)
    if model.task != 'detect':
        raise ValueError('Only raw detection weights are supported')
    family = model_family(model.model)
    select_raw_detection(model.model)
    output = Path(model.export(format='onnx', imgsz=size, batch=1, dynamic=not fixed,
                               simplify=False, opset=17, half=half, nms=None, device=0 if half else 'cpu'))
    graph = onnx.load(output)
    onnx.checker.check_model(graph)
    metadata = {entry.key: entry.value for entry in graph.metadata_props}
    if metadata.get('end2end', '').lower() in ('true', '1'):
        raise ValueError('Export selected end-to-end output instead of raw one-to-many detection')
    inp, out = graph.graph.input, graph.graph.output
    if len(inp) != 1 or len(out) != 1 or len(inp[0].type.tensor_type.shape.dim) != 4 or len(out[0].type.tensor_type.shape.dim) != 3:
        raise ValueError('Unsupported exported graph layout')
    names = class_names(model.names)
    input_type, output_type = inp[0].type.tensor_type, out[0].type.tensor_type
    expected = onnx.TensorProto.FLOAT16 if half else onnx.TensorProto.FLOAT
    if input_type.elem_type != expected or output_type.elem_type != expected:
        raise ValueError('Export did not retain the requested input and output precision')
    in_dims, out_dims = input_type.shape.dim, output_type.shape.dim
    if in_dims[1].dim_value != 3 or out_dims[1].dim_value not in (0, 4 + len(names)):
        raise ValueError('Export must have RGB NCHW input and raw [1,4+classes,N] output')
    if fixed and (in_dims[2].dim_value != size or in_dims[3].dim_value != size):
        raise ValueError(f'The checkpoint could not export at the chosen {size}x{size} size')
    manifest = dict(version=1, task='detect', layout='NCHW',
                    output='raw_yolo_omni' if family == 'yolo_omni' else 'raw_yolo11',
                    model_family=family, names=names,
                    sha256=hashlib.sha256(output.read_bytes()).hexdigest(), input_size=size, dynamic=not fixed)
    if half:
        manifest['precision'] = 'fp16'
    Path(str(output) + '.json').write_text(json.dumps(manifest, indent=2) + '\n')
    return output


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--weights', default='yolo11n.pt')
    p.add_argument('--size', type=int, default=320)
    p.add_argument('--fixed', action='store_true')
    p.add_argument('--half', action='store_true', help='Export FP16 ONNX using CUDA PyTorch')
    p.add_argument('--omni-source', default='', help='Optional path to the YOLO-Omni repository')
    a = p.parse_args()
    if a.size < 32 or a.size > 1024 or a.size % 32:
        p.error('Size must be 32..1024 in multiples of 32')
    output = export_model(a.weights, a.size, a.fixed, a.omni_source, a.half)
    print(f'Exported {output} and {output}.json. TensorRT engines will be built on the receiver GPU.')


if __name__ == '__main__':
    main()
