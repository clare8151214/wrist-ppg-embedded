"""Regression checks for grouped evaluation, missing labels and integer inference."""
import sys
import unittest
from pathlib import Path
import numpy as np

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"/"tinyml"))
from train import score, arrays, infer


class SqiTests(unittest.TestCase):
    def test_threshold_denominators(self):
        values=score(np.array([5.,5.01,1.,np.nan,8.]),np.array([1,1,0,0,0],bool))
        self.assertEqual((values['tp'],values['fp'],values['fn'],values['tn']),(1,1,1,1))
        self.assertEqual((values['coverage'],values['f1'],values['false_trust']),(0.4,0.5,0.5))
        empty=score(np.array([7.,np.nan]),np.zeros(2,bool))
        for key in ('f1','false_trust','mae_bpm'):
            self.assertIsNone(empty[key])

    def test_subject_and_record_boundaries(self):
        rows=[]
        for label in ('WRIST','BIDMC'):
            for i in range(8):
                for j in range(2):
                    row=dict(source=label,record=str(i),state='LOW_SIGNAL',reference='75',
                             candidate='70',eligible_ml='1')
                    if label=='WRIST':
                        row.update(subject=str(i),record=str(i)+'_'+str(j))
                    row.update({'x'+str(k):str(k-5) for k in range(10)})
                    rows.append(row)
        _,groups,folds,x,errors,active,rule=arrays(rows)
        self.assertTrue(active.all() and not rule.any())
        self.assertTrue((errors==5).all())
        self.assertEqual(len(np.unique(folds)),8)
        for g in set(groups):
            self.assertEqual(len(set(folds[groups==g])),1)
        for r in rows:
            r['reference']='99'
        np.testing.assert_array_equal(arrays(rows)[3],x)

    def test_integer_clipping_rounding_and_zero(self):
        def layer(mul,offset):
            return (np.array([[mul]],np.int8),np.array([offset],np.int32),1)
        x=np.array([[-127],[0],[1],[127]],np.int8)
        y=infer(x,[layer(1,0),layer(2,0),layer(1,0)])
        np.testing.assert_array_equal(y,[False,False,True,True])
        y=infer(x,[layer(127,0),layer(2,0),layer(1,-127)])
        self.assertFalse(y.any())


if __name__=='__main__':
    unittest.main()
